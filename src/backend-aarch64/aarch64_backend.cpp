// AArch64 native backend driver (§1.2.7, §4).
#include "backend-aarch64/aarch64_backend.h"

#include <algorithm>
#include <cstring>
#include <functional>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "backend-aarch64/calling_convention.h"
#include "backend-aarch64/dwarf.h"
#include "backend-aarch64/elf_writer.h"
#include "backend-aarch64/isel.h"
#include "backend-aarch64/jni_calls.h"
#include "backend-aarch64/regalloc.h"
#include "runtime/td_jni_cache.h"

namespace tiedirect {

namespace {

// Backend diagnostic codes (domain TD-N-*, §0.5).
constexpr const char* kErrUnknownSuper = "TD-N-204";
constexpr const char* kErrCyclicClass = "TD-N-208";
constexpr const char* kErrMissingEntry = "TD-N-301";
constexpr const char* kErrEntryNoClass = "TD-N-302";

uint32_t align_up(uint32_t value, uint32_t alignment) {
  return (value + alignment - 1) / alignment * alignment;
}

std::string file_path_for(const IrModule& module, const SourceRange& range) {
  if (range.begin.file < module.files.size()) {
    return module.files[range.begin.file];
  }
  return "";
}

void report_diag(Diagnostics& diags, const IrModule& module,
                 const char* code, const std::string& message,
                 const SourceRange& range) {
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = code;
  d.message = message;
  d.range = range;
  d.file_path = file_path_for(module, range);
  diags.report(d);
}

bool is_call_op(IrOp op) {
  return op == IrOp::Call || op == IrOp::CallVirtual ||
         op == IrOp::CallBuiltin || op == IrOp::CallNative ||
         op == IrOp::CallBinding ||
         // D-INT-49: CallCode lowers to BLs (td_jni_env +
         // emit_jni_call), LoadClass to a BL (td_jni_load_app_class),
         // NewArray to a BL (td_array_new), Alloc to a BL
         // (td_alloc). A function whose only call is one of these
         // used to be treated as a leaf (no frame, x30 unsaved), so
         // the first BL clobbered the return address and ret looped
         // forever (found by the D-INT-49 qemu test).
         op == IrOp::CallCode || op == IrOp::LoadClass ||
         op == IrOp::NewArray || op == IrOp::Alloc;
}

// JNI package escaping (§4.6): '.' and '/' become '_', '_' becomes
// "_1", one pass over the original (D-INT-33). Non-ASCII bytes pass
// through verbatim: a JS interface method name may be Chinese, and
// PKG-448 computes the expected export from the DEX native name with
// this same rule, so the backend must produce the identical bytes.
std::string jni_escape_package(const std::string& package) {
  std::string out;
  for (char c : package) {
    if (c == '_') {
      out += "_1";
    } else if (c == '.' || c == '/') {
      out += '_';
    } else {
      out += c;
    }
  }
  return out;
}

// JS trampoline export symbol (stage-3 W6, §4.3):
// Java_<pkg>_<simple>_nativeJs_<method>, where <pkg> is the dotted app
// package, <simple> the bridge class's simple name (last segment of
// the Tie qualified name), and the method part is the DEX native name
// "nativeJs_<method>" escaped as a whole -- so the '_' inside it
// becomes "_1" ("nativeJs_greet" -> "nativeJs_1greet"), exactly what
// the PKG-448 verifier computes from the DEX declaration. The
// trampoline is emitted under this symbol (never mangle_name, which
// would hex-escape the Chinese bytes the verifier expects verbatim).
std::string js_trampoline_export_symbol(const std::string& package,
                                        const std::string& class_name,
                                        const std::string& method_name) {
  std::string simple = class_name;
  size_t dot = simple.rfind('.');
  if (dot != std::string::npos) simple = simple.substr(dot + 1);
  return "Java_" + jni_escape_package(package) + "_" +
         jni_escape_package(simple) + "_" +
         jni_escape_package("nativeJs_" + method_name);
}

// Dotted DEX class name of a JS bridge class: <pkg>.<simple> (the
// runtime's td_register_natives_for_class takes the dotted form; the
// DEX side builds the same class as <pkg>/<simple>).
std::string js_bridge_dotted_name(const std::string& package,
                                  const std::string& class_name) {
  std::string simple = class_name;
  size_t dot = simple.rfind('.');
  if (dot != std::string::npos) simple = simple.substr(dot + 1);
  return package + "." + simple;
}

}  // namespace

// D-INT-80: the Activity-carrier JNI entry symbol (see the header).
// The generated onCreate calls nativeOnActivityCreate(this); ART
// resolves it by this exact name, and the driver uses it as the
// link GC root in Activity mode (LinkOptions.entry_symbol). Defined
// at tiedirect scope (not the anonymous namespace above) so the
// driver and the tests can link against it.
std::string activity_carrier_entry_symbol(const std::string& package) {
  if (package.empty()) return "";
  return "Java_" + jni_escape_package(package) +
         "_TieDirectActivity_nativeOnActivityCreate";
}

AArch64Backend::AArch64Backend(const IrModule& ir,
                               const BindingTable* bindings,
                               Diagnostics& diags)
    : ir_(ir), bindings_(bindings), diags_(diags) {}

ObjectFile AArch64Backend::emit_object() {
  ObjectFile out;
  (void)bindings_;  // Stage 1 performs no binding queries (see header).

  // ---------------------------------------------------------- class layouts
  // Object layout (§4.4): vtable pointer at offset 0, base-class fields
  // first, each field at its natural alignment, size padded to 8.
  std::unordered_map<std::string, const IrClass*> class_by_name;
  for (const IrClass& cls : ir_.classes) {
    class_by_name[cls.qualified_name] = &cls;
  }
  std::unordered_map<std::string, ClassLayout> layouts;
  std::unordered_set<std::string> visiting;
  std::function<const ClassLayout*(const std::string&)> layout_for =
      [&](const std::string& name) -> const ClassLayout* {
    auto done = layouts.find(name);
    if (done != layouts.end()) return &done->second;
    auto it = class_by_name.find(name);
    if (it == class_by_name.end()) return nullptr;
    // The real IrClass carries no source range, so layout diagnostics
    // use a default range (file 0, line 1).
    const SourceRange no_range{};
    if (!visiting.insert(name).second) {
      report_diag(diags_, ir_, kErrCyclicClass,
                  "循环继承：类 '" + name + "' 在自己的继承链里", no_range);
      return nullptr;
    }
    ClassLayout layout;
    layout.qualified_name = name;
    uint32_t offset = 8;  // vtable pointer
    const IrClass& cls = *it->second;
    if (!cls.base_name.empty()) {
      const ClassLayout* super = layout_for(cls.base_name);
      if (super == nullptr) {
        // A base class from another module (e.g. a builtin such as 活动
        // with no methods in this module) means an empty prefix: the
        // IR builder (build_class) treats a missing base exactly this
        // way, so the backend must too. A cycle is already reported
        // above; a genuinely unknown base is not an error here because
        // sema already validated the inheritance chain.
        if (class_by_name.find(cls.base_name) == class_by_name.end()) {
          layout.fields.clear();
          offset = 8;
        } else {
          visiting.erase(name);
          return nullptr;
        }
      } else {
        layout.fields = super->fields;
        offset = super->object_size;
      }
    }
    for (const IrField& field : cls.fields) {
      if (field.is_static) continue;  // static fields are globals, not in objects
      const uint32_t align = type_alignment(field.type);
      offset = align_up(offset, align);
      layout.fields.push_back(
          FieldLayout{field.name, offset, field.type});
      offset += type_size_bytes(field.type);
    }
    layout.object_size = align_up(offset, 8);
    visiting.erase(name);
    auto inserted = layouts.emplace(name, std::move(layout));
    return &inserted.first->second;
  };
  for (const IrClass& cls : ir_.classes) {
    layout_for(cls.qualified_name);
  }
  if (diags_.has_errors()) return out;

  // ---------------------------------------------------------- string layout
  // .rodata.str: module string table in order, UTF-8 bytes + NUL each.
  std::vector<uint8_t> rodata_str;
  std::unordered_map<uint32_t, uint32_t> string_offsets;
  for (uint32_t i = 0; i < ir_.string_table.size(); ++i) {
    string_offsets[i] = static_cast<uint32_t>(rodata_str.size());
    const std::string& s = ir_.string_table[i];
    rodata_str.insert(rodata_str.end(), s.begin(), s.end());
    rodata_str.push_back(0);
  }

  // JS trampolines (stage-3 W6): the __td_js_methods table entries
  // point at NUL-terminated strings in .rodata.str; intern the class
  // dotted name, the "nativeJs_<method>" name and the JNI signature
  // here (deduped by content), recording their offsets. Only when the
  // app package is known: without it neither the DEX class name nor
  // the JNI export symbol can be formed (same rule as the stage-2
  // carrier forwarders -- a package-less build has no WebView and no
  // DEX bridge, so the trampolines stay ordinary mangled functions
  // and no table is emitted; the runtime's weak table symbols make
  // the missing table safe).
  std::vector<const IrFunction*> js_trampolines;
  std::unordered_map<std::string, uint32_t> js_string_offsets;
  if (!app_package_.empty()) {
    for (const IrFunction& fn : ir_.functions)
      if (fn.is_js_trampoline) js_trampolines.push_back(&fn);
    auto intern_js_string = [&](const std::string& s) {
      auto it = js_string_offsets.find(s);
      if (it != js_string_offsets.end()) return it->second;
      uint32_t off = static_cast<uint32_t>(rodata_str.size());
      rodata_str.insert(rodata_str.end(), s.begin(), s.end());
      rodata_str.push_back(0);
      js_string_offsets[s] = off;
      return off;
    };
    for (const IrFunction* fn : js_trampolines) {
      intern_js_string(js_bridge_dotted_name(app_package_, fn->class_name));
      intern_js_string("nativeJs_" + fn->js_method_name);
      intern_js_string(fn->js_jni_signature);
    }
  }

  // ---------------------------------------------------------- globals
  // The real IrGlobal carries no constant initializer, so every global
  // is a zero-initialized .bss object (§4.3: .data globals need a
  // non-zero constant init the IR cannot express yet). Static class
  // fields are emitted the same way, named "<class>.<field>".
  struct GlobalEmit {
    std::string qualified_name;
    std::string section;
    uint32_t size = 8;
    uint32_t align = 8;
  };
  std::vector<GlobalEmit> global_emits;
  std::unordered_map<std::string, std::string> global_sections;
  auto add_global = [&](const std::string& qualified_name,
                        const IrType& type) {
    GlobalEmit emit;
    emit.qualified_name = qualified_name;
    emit.section = ".bss." + mangle_name(qualified_name);
    emit.size = type_size_bytes(type);
    emit.align = type_alignment(type);
    global_sections[qualified_name] = emit.section;
    global_emits.push_back(emit);
  };
  for (const IrGlobal& global : ir_.globals) {
    add_global(global.qualified_name, global.type);
  }
  for (const IrClass& cls : ir_.classes) {
    for (const IrField& field : cls.fields) {
      if (!field.is_static) continue;
      add_global(cls.qualified_name + "." + field.name, field.type);
    }
  }

  // ---------------------------------------------------------- functions
  struct EmittedFunction {
    std::string name;         // qualified IR name
    std::string section_name;
    std::string symbol;
    CodeBuffer code;
    std::vector<LineRow> lines;
    uint32_t code_size = 0;
    bool is_external = false;
    bool has_frame = false;
    uint32_t frame_size = 0;
    SourceRange range;
  };
  std::vector<EmittedFunction> emitted;
  std::unordered_set<std::string> defined_symbols;
  for (const IrFunction& fn : ir_.functions) {
    // 第 3 段 W4：生命周期覆写是 DEX 方法（载体 Activity 子类的
    // 方法体，含 super 调用 / 合成类实例化），原生侧不编译（isel
    // 拒 CallSuper/SynthNew，TD-N-201）；DEX 后端从 ir.functions
    // 读 is_lifecycle_override 编译。
    if (fn.is_lifecycle_override) continue;
    // Leaf + outgoing stack args for the frame.
    bool is_leaf = true;
    uint32_t max_outgoing = 0;
    for (const IrBasicBlock& block : fn.blocks) {
      for (const IrInstruction& inst : block.instructions) {
        if (is_call_op(inst.op)) {
          is_leaf = false;
          if (inst.has_signature) {
            max_outgoing = std::max(
                max_outgoing, stack_args_size(inst.signature));
          }
        }
      }
    }
    const RegAllocResult alloc = allocate_registers(fn);
    const uint32_t num_slots = static_cast<uint32_t>(fn.params.size() +
                                                     fn.locals.size());
    const FrameLayout frame = compute_frame_layout(
        num_slots, alloc.spill_slot_count, max_outgoing, is_leaf);
    IselContext ctx;
    ctx.module = &ir_;
    ctx.string_offsets = &string_offsets;
    ctx.class_layouts = &layouts;
    ctx.global_sections = &global_sections;
    ctx.diags = &diags_;
    FunctionCode code = select_function(fn, alloc, frame, ctx);
    EmittedFunction ef;
    ef.name = fn.qualified_name;
    // Stage-3 W6: a JS trampoline is emitted under its explicit JNI
    // export symbol (Java_<pkg>_<simple>_nativeJs_<method>) when the
    // app package is known, so the PKG-448 verifier finds it and
    // RegisterNatives can bind it; without a package it falls back to
    // the mangled name like any other function (and no table is
    // emitted -- see the string-layout note above).
    ef.symbol = fn.is_js_trampoline && !app_package_.empty()
                    ? js_trampoline_export_symbol(app_package_,
                                                  fn.class_name,
                                                  fn.js_method_name)
                    : mangle_name(fn.qualified_name);
    ef.section_name = ".text." + ef.symbol;
    ef.code_size = static_cast<uint32_t>(code.code.size_bytes());
    ef.is_external = true;  // no is_exported flag in the real IR: all global
    ef.has_frame = frame.needs_frame;
    ef.frame_size = frame.frame_size;
    ef.range = fn.range;
    ef.lines = std::move(code.lines);
    ef.code = std::move(code.code);
    defined_symbols.insert(ef.symbol);
    emitted.push_back(std::move(ef));
  }
  if (diags_.has_errors()) return out;

  // ---------------------------------------------------------- entry wrapper
  // Find the 创建完毕 handler: the class events table first (the event
  // named "创建完毕" -> handler_name), then a name-contains fallback.
  const IrFunction* handler = nullptr;
  const IrClass* owner = nullptr;
  for (const IrClass& cls : ir_.classes) {
    for (const IrEventInfo& event : cls.events) {
      if (event.name != "创建完毕") continue;
      for (const IrFunction& fn : ir_.functions) {
        if (fn.qualified_name == event.handler_name) {
          handler = &fn;
          owner = &cls;
          break;
        }
      }
      if (handler != nullptr) break;
    }
    if (handler != nullptr) break;
  }
  if (handler == nullptr) {
    for (const IrFunction& fn : ir_.functions) {
      if (fn.qualified_name.find("创建完毕") != std::string::npos) {
        handler = &fn;
        break;
      }
    }
  }
  if (handler == nullptr) {
    report_diag(diags_, ir_, kErrMissingEntry,
                "找不到创建完毕事件处理函数：问候程序须有一个含“创建完毕”的方法",
                SourceRange{});
    return out;
  }
  if (owner == nullptr) {
    // Owning class: longest class name that prefixes the handler name.
    size_t best_prefix = 0;
    for (const IrClass& cls : ir_.classes) {
      if (handler->qualified_name.compare(0, cls.qualified_name.size(),
                                          cls.qualified_name) == 0 &&
          handler->qualified_name.size() > cls.qualified_name.size() &&
          handler->qualified_name[cls.qualified_name.size()] == '.' &&
          cls.qualified_name.size() > best_prefix) {
        owner = &cls;
        best_prefix = cls.qualified_name.size();
      }
    }
    if (owner == nullptr && !ir_.classes.empty()) {
      owner = &ir_.classes[0];
    }
  }
  if (handler->signature.has_this && owner == nullptr) {
    report_diag(diags_, ir_, kErrEntryNoClass,
                "创建完毕处理函数需要实例，但模块中没有类",
                handler->range);
    return out;
  }
  // The class init function (__td_init: event registrations +
  // @组件配置), if the owner class has one. The wrapper calls it
  // after allocating the instance so events are registered before
  // the 创建完毕 handler runs (stage 1 never called it: the wrapper
  // allocated the instance directly, so no event was ever
  // registered for the main window).
  const IrFunction* init_fn = nullptr;
  if (owner != nullptr) {
    const std::string init_name = owner->qualified_name + ".__td_init";
    for (const IrFunction& fn : ir_.functions) {
      if (fn.qualified_name == init_name) {
        init_fn = &fn;
        break;
      }
    }
  }
  EmittedFunction wrapper;
  // D-INT-80: the entry point follows the carrier kind. Native mode
  // keeps ANativeActivity_onCreate (the framework calls it through
  // loadNativeCode). Activity mode emits the JNI entry the generated
  // onCreate calls (nativeOnActivityCreate): it needs the app
  // package for the JNI name, so an empty package is a hard error
  // (the DEX side will reference a package-qualified name the
  // backend cannot form — a silent fallback would link a .so ART
  // can never resolve).
  const bool is_activity = carrier_kind_ == CarrierKind::kActivity;
  const std::string entry_symbol =
      is_activity ? activity_carrier_entry_symbol(app_package_)
                  : "ANativeActivity_onCreate";
  if (is_activity && entry_symbol.empty()) {
    report_diag(diags_, ir_, kErrMissingEntry,
                "Activity 载体需要应用包名以生成 JNI 入口 "
                "nativeOnActivityCreate，但未传入包名",
                handler->range);
    return out;
  }
  wrapper.name = entry_symbol;
  wrapper.symbol = entry_symbol;
  wrapper.section_name = ".text." + entry_symbol;
  wrapper.is_external = true;
  wrapper.has_frame = true;
  // Stage 2: 16 bytes of spill below the frame for the instance
  // pointer (kept across the __td_init / td_set_activity_handle
  // calls), exactly the isel prologue shape (sub sp right after mov
  // fp), so the .eh_frame CFA program stays exact.
  // D-INT-59: the 16 bytes are always allocated (not only when the
  // handler has `this`): [sp, 0] is the instance (when there is
  // one), [sp, 8] is the "deferred" flag (1 = onStart was wired,
  // 创建完毕 will run from onStart; 0 = wiring was skipped, the
  // handler must be dispatched here). The frame is 16-byte aligned
  // either way, so the CFA offset (16 + frame_size) stays exact.
  wrapper.frame_size = 16;
  wrapper.range = handler->range;
  {
    CodeBuffer& buf = wrapper.code;
    buf.set_next_label(0);
    buf.push_fp_lr();
    buf.mov_reg(kFramePointerReg, kStackPointerReg, true);
    buf.sub_imm(kStackPointerReg, kStackPointerReg, 16, true);
    // D-INT-64: reset the 创建完毕 once-flag for this new activity
    // instance. The flag lives in process-global .bss; without a
    // reset a second entry in the same process (activity recreated
    // after BACK, or a new instance on top of a live one) never
    // re-runs 创建完毕 on its onStart, so the new instance never
    // registers its receiver or requests permission (V19
    // second-entry log: only "jni vm captured" + "activity handle
    // set", no receiver, no permission). The wrapper runs once per
    // ANativeActivity_onCreate, i.e. once per instance; a restart
    // (onStop -> onStart) does not come through here, so the
    // exactly-once-per-instance guarantee is preserved.
    buf.adrp_add(9, ".bss.__td_created_dispatched", 0);
    buf.mov_const64(10, 0);
    buf.str_imm(10, 9, 0, ir_type(IrTypeKind::I64));
    // D-INT-80 (Activity path): no input-queue wiring — the
    // Activity path has no AInputQueue and no native window. The
    // deferred flag ([sp, 8]) is 1 whenever the framework called
    // the entry with a real activity (onStart will fire after
    // onCreate returns), 0 only when activity == NULL (the qemu
    // harness, where onStart never fires and the handler must be
    // dispatched inline below).
    if (is_activity) {
      buf.mov_const64(9, 1);
      const uint32_t activity_ok = buf.alloc_label();
      buf.cbnz_label(2, activity_ok, true);  // cbnz x2, activity_ok
      buf.mov_const64(9, 0);
      buf.bind_label(activity_ok);
      buf.str_imm(9, kStackPointerReg, 8, ir_type(IrTypeKind::I64));
    } else {
      // Stage 2 input-pump wiring (§5.2 step 1): activity->callbacks->
      // onInputQueueCreated/Destroyed = td_on_input_queue_created/
      // destroyed. ANativeActivityCallbacks layout (NDK
      // native_activity.h): callbacks at activity+0,
      // onInputQueueCreated at +88, onInputQueueDestroyed at +96. The
      // addresses come from the .data.rel.ro.tdinputcbs pointer table
      // (ABS64 relocs: PIC code cannot take a function address with
      // adrp+add, there is no GOT load in the encoder). Guarded: the
      // qemu harness calls the wrapper with activity == 0, and a null
      // callbacks table must not fault.
      // D-INT-59: also wire activity->callbacks->onStart (offset 0) to
      // td_on_start_dispatch_created (third table entry, offset 16).
      // 创建完毕 must NOT run here: this wrapper runs inside
      // super.onCreate (NativeActivity.onCreate -> loadNativeCode ->
      // ANativeActivity_onCreate), i.e. before the carrier's onCreate
      // (DEX) override body — so any field the override writes (e.g.
      // the WebView the onCreate @code creates) is still null when
      // 创建完毕 / $code reads it, and the resulting NPE is silently
      // cleared by emit_jni_call (black screen, no log). Dispatching
      // 创建完毕 from onStart (framework calls NativeActivity.onStart
      // after the whole onCreate returns) makes the override's field
      // writes visible first. The dispatch function guards itself to
      // run exactly once (onStart may repeat on restart).
      const uint32_t skip_wiring = buf.alloc_label();
      // Deferred flag ([sp, 8]) starts at 0 (not deferred: dispatch
      // the handler here). Set to 1 only when onStart is wired.
      buf.mov_const64(9, 0);
      buf.str_imm(9, kStackPointerReg, 8, ir_type(IrTypeKind::I64));
      buf.cbz_label(0, skip_wiring, true);  // cbz x0, skip
      buf.adrp_add(9, ".data.rel.ro.tdinputcbs", 0);
      buf.ldr_imm(10, 9, 0, ir_type(IrTypeKind::Ptr));
      buf.ldr_imm(11, 9, 8, ir_type(IrTypeKind::Ptr));
      buf.ldr_imm(13, 9, 16, ir_type(IrTypeKind::Ptr));
      buf.ldr_imm(12, 0, 0, ir_type(IrTypeKind::Ptr));
      buf.cbz_label(12, skip_wiring, true);  // cbz x12, skip
      buf.str_imm(10, 12, 88, ir_type(IrTypeKind::Ptr));
      buf.str_imm(11, 12, 96, ir_type(IrTypeKind::Ptr));
      buf.str_imm(13, 12, 0, ir_type(IrTypeKind::Ptr));
      // Wiring succeeded: defer 创建完毕 to onStart.
      buf.mov_const64(9, 1);
      buf.str_imm(9, kStackPointerReg, 8, ir_type(IrTypeKind::I64));
      buf.bind_label(skip_wiring);
    }
    // D-INT-80: Activity path — td_activity_init(env, activity):
    // x0 is already the JNIEnv*, x1 takes the activity from x2.
    // Native path — td_input_init(activity) with x0 = activity.
    if (is_activity) {
      buf.mov_reg(1, 2, true);  // mov x1, x2
      buf.bl_symbol("td_activity_init");
    } else {
      // td_input_init(activity): remember the activity for
      // ANativeActivity_finish (x0 still holds activity).
      buf.bl_symbol("td_input_init");
    }
    if (handler->signature.has_this) {
      const ClassLayout* owner_layout = nullptr;
      auto it = layouts.find(owner->qualified_name);
      if (it != layouts.end()) owner_layout = &it->second;
      if (owner_layout == nullptr) {
        report_diag(diags_, ir_, kErrUnknownSuper,
                    "找不到创建完毕处理函数的所属类 '" +
                        owner->qualified_name + "'",
                    handler->range);
        return out;
      }
      buf.mov_const64(0, owner_layout->object_size);
      buf.bl_symbol("td_alloc");
      const std::string vtable_section = ".data.rel.ro." +
                                         mangle_name(owner->qualified_name) +
                                         ".vtable";
      buf.adrp_add(kScratchReg0, vtable_section, 0);
      buf.str_imm(kScratchReg0, 0, 0, ir_type(IrTypeKind::Ptr));
      // Stage 2: run the class init (event registrations) and publish
      // the instance handle before the 创建完毕 handler. x0 holds the
      // instance; spill it across the calls (both clobber x0).
      buf.str_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));
      if (init_fn != nullptr) {
        buf.bl_symbol(mangle_name(init_fn->qualified_name));
        buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));
      }
      buf.bl_symbol("td_set_activity_handle");
      buf.ldr_imm(0, kStackPointerReg, 0, ir_type(IrTypeKind::Ptr));
    }
    // D-INT-59: do NOT call the 创建完毕 handler here when onStart
    // was wired (deferred flag [sp, 8] == 1). This entry runs
    // inside super.onCreate (native: NativeActivity.onCreate ->
    // loadNativeCode; Activity: the generated onCreate, before the
    // user onCreate$td body), before the carrier's onCreate
    // override body; the handler now runs from the onStart callback
    // (td_on_start_dispatch_created), after onCreate returns, so the
    // override's field writes are visible. The instance handle is
    // already published, so the dispatch function can find it via
    // td_activity_handle.
    // If wiring was skipped (flag == 0: activity/callbacks null,
    // e.g. the qemu harness, where onStart will never fire),
    // dispatch here via td_on_start_dispatch_created so the handler
    // still runs exactly once (its once-flag guards the later
    // onStart, if any).
    {
      buf.ldr_imm(9, kStackPointerReg, 8, ir_type(IrTypeKind::I64));
      const uint32_t skip_dispatch = buf.alloc_label();
      buf.cbnz_label(9, skip_dispatch, true);
      buf.bl_symbol("td_on_start_dispatch_created");
      buf.bind_label(skip_dispatch);
    }
    buf.add_imm(kStackPointerReg, kStackPointerReg, 16, true);
    buf.pop_fp_lr();
    buf.ret();
    buf.resolve_branches();
    buf.resolve_pools();
    wrapper.code_size = static_cast<uint32_t>(buf.size_bytes());
    wrapper.lines.push_back(LineRow{0, handler->range});
  }
  defined_symbols.insert(wrapper.symbol);
  emitted.push_back(std::move(wrapper));

  // ---------------------------------------------------------- onStart dispatch
  // D-INT-59: td_on_start_dispatch_created — the onStart callback.
  // Native mode: wired by the wrapper above (callbacks+0). Activity
  // mode: reached through the Java_* nativeOnStart forwarder (the
  // generated onStart calls it). Emitted for both carriers.
  // Dispatches the 创建完毕 handler exactly once, on the first
  // onStart. At that point the carrier's onCreate (DEX) override
  // has run to completion, so the fields it writes (e.g. the
  // WebView the onCreate @code creates) are visible to 创建完毕 /
  // $code. The handler takes the instance (this) in x0, obtained
  // via td_activity_handle (published by the wrapper). Guarded
  // against a null handle (defensive: onStart always follows
  // onCreate, but a null handle must never reach the handler).
  // The wrapper also calls this function directly when onStart
  // could not be wired (activity/callbacks null, e.g. the qemu
  // harness): the once-flag then makes the later onStart (if any)
  // a no-op, so the handler still runs exactly once.
  {
    EmittedFunction dispatch;
    dispatch.name = "td_on_start_dispatch_created";
    dispatch.symbol = "td_on_start_dispatch_created";
    dispatch.section_name = ".text.td_on_start_dispatch_created";
    dispatch.is_external = true;
    dispatch.has_frame = true;
    dispatch.frame_size = 0;
    dispatch.range = handler->range;
    CodeBuffer& buf = dispatch.code;
    buf.set_next_label(0);
    buf.push_fp_lr();
    buf.mov_reg(kFramePointerReg, kStackPointerReg, true);
    // Once-flag (.bss.__td_created_dispatched, zero-initialised):
    // if already dispatched, return.
    buf.adrp_add(9, ".bss.__td_created_dispatched", 0);
    buf.ldr_imm(10, 9, 0, ir_type(IrTypeKind::I64));
    const uint32_t done = buf.alloc_label();
    buf.cbnz_label(10, done, true);
    buf.mov_const64(10, 1);
    buf.str_imm(10, 9, 0, ir_type(IrTypeKind::I64));
    if (handler->signature.has_this) {
      // x0 = td_activity_handle(); if null, skip the handler.
      buf.bl_symbol("td_activity_handle");
      buf.cbz_label(0, done, true);
      buf.bl_symbol(mangle_name(handler->qualified_name));
    } else {
      // No `this`: the handler takes no instance; call it directly.
      buf.bl_symbol(mangle_name(handler->qualified_name));
    }
    buf.bind_label(done);
    buf.pop_fp_lr();
    buf.ret();
    buf.resolve_branches();
    buf.resolve_pools();
    dispatch.code_size = static_cast<uint32_t>(buf.size_bytes());
    dispatch.lines.push_back(LineRow{0, handler->range});
    defined_symbols.insert(dispatch.symbol);
    emitted.push_back(std::move(dispatch));
  }

  // ---------------------------------------------------------- Java_* forwarders
  // Stage 2 (§2.3): the DEX carrier classes' native methods, as
  // one-instruction branches to the td_on_* runtime helpers (the
  // JNI arguments already arrive in x0..x5, exactly the helpers'
  // AAPCS64 argument order, so a tail branch is the whole body; all
  // conversion lives in td_runtime.c). Only when the app package is
  // known — without it no JNI name can be formed. The driver passes
  // ManifestDecl.package_name (see stage2/w3-w4-NOTES.md).
  if (!app_package_.empty()) {
    const std::string jni_pkg = jni_escape_package(app_package_);
    struct Forwarder {
      const char* carrier;
      const char* method;
      const char* helper;
      // D-INT-80: true = only emitted in Activity mode (the
      // Activity-carrier natives; the native DEX carrier does not
      // declare them, and the forwarder count test pins the
      // native table exactly — 27 in native mode, + 3 Activity-only
      // in Activity mode).
      bool activity_only = false;
    };
    const Forwarder kForwarders[] = {
        {"TieDirectActivity", "nativeOnPermissionResult",
         "td_on_permission_result"},
        {"TieDirectActivity", "nativeOnActivityResult",
         "td_on_activity_result"},
        // 第 4 阶段 C13：任务事件通用转发（TieDirectActivity 份；
        // TTS 双监听器份见下）。非 activity_only：Activity 载体在
        // 两种载体模式下都有 onRequestPermissionsResult 转发。
        {"TieDirectActivity", "nativeOnTaskEvent", "td_on_task_event"},
        // S4-CF-N4 (b)：dispatch 转发。原生载体 (b) 起声明
        // nativeOnTouchEvent/nativeOnKeyEvent（Activity 载体一直
        // 声明）；须有静态导出作 V-S7 核对依据，否则任何原生载体
        // 应用都在 PKG-448 失败——V-S7 的该核对只在 lib_name 非空
        // （原生模式）时跑，Activity 模式因无 lib_name 不跑
        // （见 apk_verify.cpp 的注释与 D-INT-80 的载体接线注释），
        // 故 Activity 载体一直缺这两个导出也未被拦住。helper 即
        // 运行时已有的 td_on_touch_event/td_on_key_event
        // （kActivityNatives 表同款入口；ART 优先走注册表，静态
        // 导出是备用解析路径与 V-S7 核对依据，与模板类同款）。
        {"TieDirectActivity", "nativeOnTouchEvent", "td_on_touch_event"},
        {"TieDirectActivity", "nativeOnKeyEvent", "td_on_key_event"},
        // S4-DBG (D-INT-112 教训)：7 个缎带 native 的静态导出。
        // 非 activity_only：两载体都声明（原生载体也调
        // setupDebugSurface）；CF-4 的 nativeOnTouchEvent/
        // nativeOnKeyEvent 就因缺项致 V-S7 PKG-448 在原生模式自验
        // 失败（V-S7 的该核对只在 lib_name 非空时跑），同款缺口不
        // 能再留。helper 即运行时新增的 td_on_debug_*/td_dbg_*
        // 函数（kActivityNatives 表同款入口）。
        {"TieDirectActivity", "nativeOnDebugSetup", "td_on_debug_setup"},
        {"TieDirectActivity", "nativeOnDebugSurfaceCreated",
         "td_on_debug_surface_created"},
        {"TieDirectActivity", "nativeOnDebugSurfaceChanged",
         "td_on_debug_surface_changed"},
        {"TieDirectActivity", "nativeOnDebugSurfaceDestroyed",
         "td_on_debug_surface_destroyed"},
        {"TieDirectActivity", "nativeOnDebugFrame", "td_on_debug_frame"},
        {"TieDirectActivity", "nativeOnDebugToggle", "td_dbg_toggle"},
        {"TieDirectActivity", "nativeOnDebugIsExpanded",
         "td_dbg_is_expanded"},
        // D-INT-115：dispatch 探针的静态导出（D-INT-112 同款缺口：
        // DEX 声明了 nativeOnDebugDispatchProbe，.so 缺此项即
        // V-S7 PKG-448；非 activity_only，两载体都调 dispatch）。
        {"TieDirectActivity", "nativeOnDebugDispatchProbe",
         "td_on_debug_dispatch_probe"},
        // D-INT-80: Activity-carrier natives. nativeOnStart branches
        // to the backend-generated td_on_start_dispatch_created (the
        // D-INT-59 onStart dispatch, emitted for both carriers);
        // nativeOnDestroy branches to the runtime td_activity_destroy.
        // Neither is registered via RegisterNatives for the start
        // entry (its C body is backend-generated); both resolve
        // through these static exports, like the other natives.
        {"TieDirectActivity", "nativeOnStart",
         "td_on_start_dispatch_created", true},
        {"TieDirectActivity", "nativeOnDestroy", "td_activity_destroy",
         true},
        // D-75 H4：UI 恢复唤醒 tick（Activity 载体专属；NativeActivity
        // 载体不声明 nativeOnUiResume，故 activity_only，与
        // nativeOnStart/nativeOnDestroy 同款）。
        {"TieDirectActivity", "nativeOnUiResume", "td_on_ui_resume",
         true},
        {"TieDirectReceiver", "nativeOnBroadcast", "td_on_broadcast"},
        // 第 3 段 W6：5 个模板载体类的 11 个 native 转发（与第 2 段
        // 载体同形态：单指令尾分支到 td_on_* 运行时 helper）。W5 只
        // 做了 RegisterNatives 注册，未发静态 Java_* 导出，导致任
        // 何用到模板类的应用都在 V-S7 自验 PKG-448 失败（DEX 引用
        // 的 native 在 .so 中缺失）——本轮 e2e 实测发现（见报告）。
        // 与 Activity/Receiver 的 native 一样，静态导出与
        // RegisterNatives 注册并存：ART 优先走注册表，静态导出是
        // 备用解析路径与 V-S7 的核对依据。
        {"TieDirectWebViewClient", "nativeOnPageFinished",
         "td_on_page_finished"},
        {"TieDirectWebViewClient", "nativeOnReceivedError",
         "td_on_received_error"},
        {"TieDirectWebViewClient", "nativeShouldOverrideUrlLoading",
         "td_on_should_override_url_loading"},
        {"TieDirectWebChromeClient", "nativeOnProgressChanged",
         "td_on_progress_changed"},
        {"TieDirectWebChromeClient", "nativeOnJsAlert", "td_on_js_alert"},
        {"TieDirectWebChromeClient", "nativeOnJsConfirm",
         "td_on_js_confirm"},
        {"TieDirectTtsInitListener", "nativeOnTtsInit", "td_on_tts_init"},
        // 第 4 阶段 C13：任务事件通用转发（TieDirectTtsInitListener 份）。
        {"TieDirectTtsInitListener", "nativeOnTaskEvent",
         "td_on_task_event"},
        {"TieDirectTtsProgressListener", "nativeOnTtsStart",
         "td_on_tts_start"},
        {"TieDirectTtsProgressListener", "nativeOnTtsDone",
         "td_on_tts_done"},
        {"TieDirectTtsProgressListener", "nativeOnTtsError",
         "td_on_tts_error"},
        // D-INT-104：TTS 话语被停止/冲掉只发 onStop（不发 onDone），
        // 须有静态导出作 V-S7 核对依据（与 nativeOnTtsDone 同款，
        // 否则任何用到 TTS 的应用都在 PKG-448 失败）。
        {"TieDirectTtsProgressListener", "nativeOnTtsStop",
         "td_on_tts_stop"},
        // 第 4 阶段 C13：任务事件通用转发（TieDirectTtsProgressListener 份）。
        {"TieDirectTtsProgressListener", "nativeOnTaskEvent",
         "td_on_task_event"},
        {"TieDirectOverlayListener", "nativeOnOverlayTouch",
         "td_on_overlay_touch"},
    };
    for (const Forwarder& fwd : kForwarders) {
      // D-INT-80: Activity-only natives are skipped in native mode.
      if (fwd.activity_only && carrier_kind_ != CarrierKind::kActivity)
        continue;
      const std::string symbol = "Java_" + jni_pkg + "_" + fwd.carrier +
                                 "_" + fwd.method;
      EmittedFunction stub;
      stub.name = symbol;
      stub.symbol = symbol;
      stub.section_name = ".text." + symbol;
      stub.is_external = true;
      stub.has_frame = false;
      stub.frame_size = 0;
      stub.range = handler->range;
      stub.code.b_symbol(fwd.helper);
      stub.code_size = static_cast<uint32_t>(stub.code.size_bytes());
      defined_symbols.insert(stub.symbol);
      emitted.push_back(std::move(stub));
    }
  }

  // ---------------------------------------------------------- ELF assembly
  std::vector<ElfSection> sections;
  std::vector<ElfSymbol> symbols;
  std::unordered_set<std::string> undefined_symbols;

  for (const EmittedFunction& ef : emitted) {
    ElfSection text;
    text.name = ef.section_name;
    text.type = kShtProgbits;
    text.flags = kShfAlloc | kShfExecinstr;
    text.align = 16;
    text.data = ef.code.bytes();
    text.relocs = ef.code.relocs();
    sections.push_back(std::move(text));
    symbols.push_back(ElfSymbol{ef.symbol,
                                ef.is_external ? kStbGlobal : kStbLocal,
                                kSttFunc, ef.section_name, 0, ef.code_size});
    for (const Reloc& reloc : ef.code.relocs()) {
      if (!reloc.symbol.empty() &&
          defined_symbols.find(reloc.symbol) == defined_symbols.end()) {
        undefined_symbols.insert(reloc.symbol);
      }
    }
  }

  // Input-pump callback pointer table (stage-2 §5.2): the wrapper
  // loads td_on_input_queue_created/destroyed from here (ABS64
  // relocs, resolved at dynamic link time). The two runtime symbols
  // are undefined here and resolved against td_runtime.o at link.
  // D-INT-80: native mode only. The Activity path has no input
  // queue and no native window, so nothing reads this table; emitting
  // it would also pull td_on_input_queue_created/destroyed in as
  // undefined symbols for no consumer.
  if (carrier_kind_ == CarrierKind::kNative) {
    ElfSection cbs;
    cbs.name = ".data.rel.ro.tdinputcbs";
    cbs.type = kShtProgbits;
    cbs.flags = kShfAlloc | kShfWrite;
    cbs.align = 8;
    cbs.data.resize(24, 0);
    cbs.relocs.push_back(
        Reloc{0, kRelocAbs64, "td_on_input_queue_created", "", 0});
    cbs.relocs.push_back(
        Reloc{8, kRelocAbs64, "td_on_input_queue_destroyed", "", 0});
    // D-INT-59: third entry (offset 16) is td_on_start_dispatch_
    // created, the onStart callback that dispatches 创建完毕. It is
    // defined in this same object (generated above), so this ABS64
    // reloc resolves at link time, not against td_runtime.o.
    cbs.relocs.push_back(Reloc{16, kRelocAbs64,
                               "td_on_start_dispatch_created", "", 0});
    sections.push_back(std::move(cbs));
    undefined_symbols.insert("td_on_input_queue_created");
    undefined_symbols.insert("td_on_input_queue_destroyed");
  }

  if (!rodata_str.empty()) {
    ElfSection rodata;
    rodata.name = ".rodata.str";
    rodata.type = kShtProgbits;
    rodata.flags = kShfAlloc;
    rodata.align = 8;
    rodata.data = rodata_str;
    sections.push_back(std::move(rodata));
  }

  // Runtime string table: __td_string_table_count (i64) followed by
  // __td_string_table (one {data ptr, len} entry per string id, data
  // via ABS64 reloc into .rodata.str). Only emitted when the module
  // has strings; the runtime declares both symbols weak, so a module
  // without strings still links.
  // D-INT-24: the table holds pointers (ABS64 relocs), so it must live
  // in .data.rel.ro (SHF_WRITE), NOT .rodata: an ABS64 reloc into a
  // read-only section becomes a TEXTREL in the linked .so, which
  // Android's linker refuses to load — and lld refuses to link at
  // all ("relocation R_AARCH64_ABS64 cannot be used against local
  // symbol"). Same pattern as the vtables below.
  if (!ir_.string_table.empty()) {
    ElfSection strtab;
    strtab.name = ".data.rel.ro.tdstrtab";
    strtab.type = kShtProgbits;
    strtab.flags = kShfAlloc | kShfWrite;
    strtab.align = 8;
    const uint32_t count = static_cast<uint32_t>(ir_.string_table.size());
    strtab.data.resize(8 + 16 * count, 0);
    const uint64_t count_value = count;
    std::memcpy(strtab.data.data(), &count_value, 8);
    for (uint32_t i = 0; i < count; ++i) {
      const uint32_t entry_off = 8 + 16 * i;
      strtab.relocs.push_back(Reloc{entry_off, kRelocAbs64, "",
                                    ".rodata.str",
                                    string_offsets[i]});
      const uint64_t len = ir_.string_table[i].size();
      std::memcpy(strtab.data.data() + entry_off + 8, &len, 8);
    }
    sections.push_back(std::move(strtab));
    symbols.push_back(ElfSymbol{"__td_string_table_count", kStbGlobal,
                                kSttObject, ".data.rel.ro.tdstrtab", 0, 8});
    symbols.push_back(ElfSymbol{"__td_string_table", kStbGlobal,
                                kSttObject, ".data.rel.ro.tdstrtab", 8,
                                16 * count});
    defined_symbols.insert("__td_string_table_count");
    defined_symbols.insert("__td_string_table");
  }

  // JS interface method table (stage-3 W6, §4.3): __td_js_method_count
  // (i64) followed by __td_js_methods (one 32-byte TdJsMethodEntry
  // per trampoline: {class_name ptr, method_name ptr, signature ptr,
  // fn_ptr}; string pointers via ABS64 reloc into .rodata.str, fn_ptr
  // via ABS64 reloc against the trampoline's JNI export symbol).
  // Same .data.rel.ro shape as __td_string_table (D-INT-24: ABS64
  // relocs must not land in a read-only section). Only when the app
  // package is known and the module has trampolines; the runtime
  // declares both symbols weak, so an app without JS methods links
  // with a NULL table (count == NULL -> 0 entries).
  if (!js_trampolines.empty()) {
    ElfSection jstab;
    jstab.name = ".data.rel.ro.tdjsmethods";
    jstab.type = kShtProgbits;
    jstab.flags = kShfAlloc | kShfWrite;
    jstab.align = 8;
    const uint32_t count =
        static_cast<uint32_t>(js_trampolines.size());
    jstab.data.resize(8 + 32 * count, 0);
    const uint64_t count_value = count;
    std::memcpy(jstab.data.data(), &count_value, 8);
    for (uint32_t i = 0; i < count; ++i) {
      const IrFunction* fn = js_trampolines[i];
      const uint32_t entry_off = 8 + 32 * i;
      const std::string cls =
          js_bridge_dotted_name(app_package_, fn->class_name);
      const std::string method = "nativeJs_" + fn->js_method_name;
      jstab.relocs.push_back(Reloc{entry_off, kRelocAbs64, "", ".rodata.str",
                                   js_string_offsets[cls]});
      jstab.relocs.push_back(Reloc{entry_off + 8, kRelocAbs64, "",
                                   ".rodata.str",
                                   js_string_offsets[method]});
      jstab.relocs.push_back(Reloc{entry_off + 16, kRelocAbs64, "",
                                   ".rodata.str",
                                   js_string_offsets[fn->js_jni_signature]});
      jstab.relocs.push_back(Reloc{
          entry_off + 24, kRelocAbs64,
          js_trampoline_export_symbol(app_package_, fn->class_name,
                                      fn->js_method_name),
          "", 0});
    }
    sections.push_back(std::move(jstab));
    symbols.push_back(ElfSymbol{"__td_js_method_count", kStbGlobal,
                                kSttObject, ".data.rel.ro.tdjsmethods", 0,
                                8});
    symbols.push_back(ElfSymbol{"__td_js_methods", kStbGlobal,
                                kSttObject, ".data.rel.ro.tdjsmethods", 8,
                                32 * count});
    defined_symbols.insert("__td_js_method_count");
    defined_symbols.insert("__td_js_methods");
  }

  // Vtables: one .data.rel.ro.<class>.vtable per class. Slots come from
  // the class hierarchy: base-class instance methods first (by
  // vtable_slot), then the class's own; an override replaces the base
  // entry at the same slot. A hole (a slot no method fills) is a null
  // pointer. The target symbol is the method's signature qualified
  // name ("Class.method").
  for (const IrClass& cls : ir_.classes) {
    auto it = layouts.find(cls.qualified_name);
    if (it == layouts.end()) continue;
    // Inheritance chain, base first (cycle-guarded).
    std::vector<const IrClass*> chain;
    {
      std::unordered_set<std::string> seen;
      const IrClass* cur = &cls;
      while (cur != nullptr && seen.insert(cur->qualified_name).second) {
        chain.push_back(cur);
        if (cur->base_name.empty()) break;
        auto base_it = class_by_name.find(cur->base_name);
        cur = base_it == class_by_name.end() ? nullptr : base_it->second;
      }
      std::reverse(chain.begin(), chain.end());
    }
    std::map<uint32_t, std::string> slots;  // slot -> function qualified name
    for (const IrClass* chain_cls : chain) {
      for (const IrMethodInfo& method : chain_cls->methods) {
        if (method.is_static) continue;
        slots[method.vtable_slot] = method.signature.qualified_name;
      }
    }
    ElfSection vtable;
    vtable.name = ".data.rel.ro." + mangle_name(cls.qualified_name) +
                  ".vtable";
    vtable.type = kShtProgbits;
    vtable.flags = kShfAlloc | kShfWrite;
    vtable.align = 8;
    const uint32_t slot_count =
        slots.empty() ? 0 : slots.rbegin()->first + 1;
    vtable.data.resize(slot_count * 8, 0);
    for (const auto& slot_entry : slots) {
      const uint32_t slot = slot_entry.first;
      const std::string target = mangle_name(slot_entry.second);
      // D-INT-58：槽位目标若无原生定义（生命周期覆写是 DEX 方法，
      // 原生侧 W4 起不编译、也不导出，见 aarch64_backend.cpp:289 与
      // :892），不得发未定义重定位——否则 .so 带强未定义符号，真机
      // dlopen 失败。无原生实现的槽位按本节注释“空洞即空指针”留空
      // （vtab.data 已全零）。原生侧永远不会虚调用生命周期覆写
      // （只由 ART 经 DEX 方法调用），空指针槽位不可达。
      if (defined_symbols.find(target) == defined_symbols.end()) continue;
      vtable.relocs.push_back(
          Reloc{slot * 8, kRelocAbs64, target, "", 0});
    }
    sections.push_back(std::move(vtable));
  }

  for (const GlobalEmit& emit : global_emits) {
    ElfSection sec;
    sec.name = emit.section;
    sec.type = kShtNobits;
    sec.flags = kShfAlloc | kShfWrite;
    sec.align = emit.align;
    sec.is_nobits = true;
    sec.nobits_size = emit.size;
    sections.push_back(std::move(sec));
    symbols.push_back(ElfSymbol{mangle_name(emit.qualified_name),
                                kStbGlobal, kSttObject, emit.section, 0,
                                emit.size});
    defined_symbols.insert(mangle_name(emit.qualified_name));
  }

  // JNI cache slots (D-BE-12, §1.2.3): one .bss pair (class slot +
  // method slot, 8 bytes each, zero-initialised) per fixed framework
  // item (ids 0..TD_JNI_CACHE_COUNT-1, filled eagerly by
  // td_jni_init_cache at JNI_OnLoad) plus one pair per IR CallBinding
  // site id (filled lazily by the JNI call sequence when CallBinding
  // lowering lands). The runtime references these symbols extern.
  // D-INT-60: all slots share ONE .bss section (.bss.__td_jni_cache),
  // addressed by id (class slot id*16, method slot id*16+8; see
  // jni_calls.h). The old layout emitted one .bss section per slot
  // (2 per call site), so a module with > 32k call sites (V12
  // multidex: 70,000 $code call sites) produced > 64k sections and
  // the ELF writer's 16-bit e_shnum/e_shstrndx truncated, yielding a
  // corrupt .o (lld: "invalid sh_type for string table section").
  // The section is sized 16 * (max_id + 1); the id space is sparse,
  // but .bss is NOBITS so the unused range costs no file bytes.
  {
    std::vector<uint32_t> cache_slot_ids;
    for (int32_t n = 0; n < TD_JNI_CACHE_COUNT; ++n) {
      cache_slot_ids.push_back(static_cast<uint32_t>(n));
    }
    for (uint32_t id : collect_jni_cache_site_ids(ir_)) {
      cache_slot_ids.push_back(id);
    }
    uint32_t max_id = 0;
    for (uint32_t id : cache_slot_ids) max_id = std::max(max_id, id);
    ElfSection bss;
    bss.name = kJniCacheSection;
    bss.type = kShtNobits;
    bss.flags = kShfAlloc | kShfWrite;
    bss.align = 8;
    bss.is_nobits = true;
    bss.nobits_size = 16 * (static_cast<uint64_t>(max_id) + 1);
    sections.push_back(std::move(bss));
    for (uint32_t id : cache_slot_ids) {
      symbols.push_back(ElfSymbol{jni_class_slot_symbol(id), kStbGlobal,
                                  kSttObject, kJniCacheSection,
                                  jni_cache_class_offset(id), 8});
      symbols.push_back(ElfSymbol{jni_method_slot_symbol(id), kStbGlobal,
                                  kSttObject, kJniCacheSection,
                                  jni_cache_method_offset(id), 8});
      defined_symbols.insert(jni_class_slot_symbol(id));
      defined_symbols.insert(jni_method_slot_symbol(id));
    }
  }

  // D-INT-59: once-flag for the onStart 创建完毕 dispatch
  // (.bss.__td_created_dispatched, 8 bytes, zero-initialised).
  // td_on_start_dispatch_created reads it via adrp_add and sets it
  // to 1 on the first dispatch, so a later onStart (activity
  // restart) does not re-run 创建完毕. A single shared section (not
  // one per app) — there is exactly one flag per module.
  {
    ElfSection bss;
    bss.name = ".bss.__td_created_dispatched";
    bss.type = kShtNobits;
    bss.flags = kShfAlloc | kShfWrite;
    bss.align = 8;
    bss.is_nobits = true;
    bss.nobits_size = 8;
    sections.push_back(std::move(bss));
    symbols.push_back(ElfSymbol{"__td_created_dispatched", kStbGlobal,
                                kSttObject, ".bss.__td_created_dispatched",
                                0, 8});
    defined_symbols.insert("__td_created_dispatched");
  }

  // DWARF.
  DwarfInput dwarf_input;
  dwarf_input.module_name = ir_.module_name;
  dwarf_input.files = ir_.files;
  for (const EmittedFunction& ef : emitted) {
    DwarfFunction df;
    df.name = ef.name;
    df.section_name = ef.section_name;
    df.code_size = ef.code_size;
    df.decl_file = ef.range.begin.file + 1;  // DWARF file index is 1-based
    df.decl_line = ef.range.begin.line;
    df.is_external = ef.is_external;
    df.has_frame = ef.has_frame;
    df.frame_size = ef.frame_size;
    for (const LineRow& row : ef.lines) {
      df.lines.push_back(DwarfLineRow{row.offset, row.loc});
    }
    dwarf_input.functions.push_back(std::move(df));
  }
  const DwarfOutput dwarf = build_dwarf(dwarf_input);
  {
    ElfSection line;
    line.name = ".debug_line";
    line.type = kShtProgbits;
    line.flags = 0;
    line.align = 1;
    line.data = dwarf.debug_line;
    line.relocs = dwarf.debug_line_relocs;
    sections.push_back(std::move(line));
    ElfSection info;
    info.name = ".debug_info";
    info.type = kShtProgbits;
    info.flags = 0;
    info.align = 1;
    info.data = dwarf.debug_info;
    info.relocs = dwarf.debug_info_relocs;
    sections.push_back(std::move(info));
    ElfSection abbrev;
    abbrev.name = ".debug_abbrev";
    abbrev.type = kShtProgbits;
    abbrev.flags = 0;
    abbrev.align = 1;
    abbrev.data = dwarf.debug_abbrev;
    sections.push_back(std::move(abbrev));
    ElfSection eh;
    eh.name = ".eh_frame";
    eh.type = kShtProgbits;
    eh.flags = kShfAlloc;
    eh.align = 8;
    eh.data = dwarf.eh_frame;
    eh.relocs = dwarf.eh_frame_relocs;
    sections.push_back(std::move(eh));
  }
  {
    ElfSection comment;
    comment.name = ".comment";
    comment.type = kShtProgbits;
    comment.flags = 0;
    comment.align = 1;
    const std::string text = "TieDirect 0.1-stage1";
    comment.data.assign(text.begin(), text.end());
    comment.data.push_back(0);
    sections.push_back(std::move(comment));
  }

  // Undefined symbols (runtime helpers, out-of-module methods): the
  // linker resolves them against the runtime library / other objects.
  // Anything defined above is excluded (a static-field symbol or a
  // string-table symbol referenced by a reloc must not also appear as
  // an undefined entry).
  for (const std::string& name : undefined_symbols) {
    if (defined_symbols.find(name) != defined_symbols.end()) continue;
    symbols.push_back(
        ElfSymbol{name, kStbGlobal, kSttNotype, "", 0, 0});
  }

  out.bytes = write_elf_object(sections, symbols);
  // D-INT-80: the entry root is the carrier entry symbol — native
  // mode exports ANativeActivity_onCreate; Activity mode exports the
  // JNI entry (added by the EmittedFunction loop below, since it
  // starts with "Java_"), and ANativeActivity_onCreate does not
  // exist in the object at all.
  if (carrier_kind_ == CarrierKind::kNative)
    out.exported_symbols.push_back("ANativeActivity_onCreate");
  for (const IrFunction& fn : ir_.functions) {
    // 第 3 段 W4：生命周期覆写原生侧不编译，故不导出（符号不存在）。
    if (fn.is_lifecycle_override) continue;
    // Stage-3 W6: a trampoline emitted under its JNI export symbol
    // has no mangled symbol to export; the Java_ symbol is added by
    // the loop below (ef.symbol starts with "Java_"). Without a
    // package the trampoline keeps its mangled name, exported here
    // like any other function.
    if (fn.is_js_trampoline && !app_package_.empty()) continue;
    out.exported_symbols.push_back(mangle_name(fn.qualified_name));
  }
  for (const EmittedFunction& ef : emitted) {
    if (ef.symbol.compare(0, 5, "Java_") == 0) {
      out.exported_symbols.push_back(ef.symbol);
    }
  }
  return out;
}

}  // namespace tiedirect
