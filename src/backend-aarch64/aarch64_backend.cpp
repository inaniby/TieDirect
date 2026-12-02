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
         op == IrOp::CallBinding;
}

// JNI package escaping (§4.6): '.' and '/' become '_', '_' becomes
// "_1". The carrier class/method names are ASCII, so they need no
// escaping (Chinese method names never enter an export symbol).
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

}  // namespace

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
    ef.symbol = mangle_name(fn.qualified_name);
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
  wrapper.name = "ANativeActivity_onCreate";
  wrapper.symbol = "ANativeActivity_onCreate";
  wrapper.section_name = ".text.ANativeActivity_onCreate";
  wrapper.is_external = true;
  wrapper.has_frame = true;
  // Stage 2: 16 bytes of spill below the frame for the instance
  // pointer (kept across the __td_init / td_set_activity_handle
  // calls), exactly the isel prologue shape (sub sp right after mov
  // fp), so the .eh_frame CFA program stays exact.
  wrapper.frame_size = handler->signature.has_this ? 16 : 0;
  wrapper.range = handler->range;
  {
    CodeBuffer& buf = wrapper.code;
    buf.set_next_label(0);
    buf.push_fp_lr();
    buf.mov_reg(kFramePointerReg, kStackPointerReg, true);
    if (handler->signature.has_this) {
      buf.sub_imm(kStackPointerReg, kStackPointerReg, 16, true);
    }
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
    {
      const uint32_t skip_wiring = buf.alloc_label();
      buf.cbz_label(0, skip_wiring, true);  // cbz x0, skip
      buf.adrp_add(9, ".data.rel.ro.tdinputcbs", 0);
      buf.ldr_imm(10, 9, 0, ir_type(IrTypeKind::Ptr));
      buf.ldr_imm(11, 9, 8, ir_type(IrTypeKind::Ptr));
      buf.ldr_imm(12, 0, 0, ir_type(IrTypeKind::Ptr));
      buf.cbz_label(12, skip_wiring, true);  // cbz x12, skip
      buf.str_imm(10, 12, 88, ir_type(IrTypeKind::Ptr));
      buf.str_imm(11, 12, 96, ir_type(IrTypeKind::Ptr));
      buf.bind_label(skip_wiring);
    }
    // td_input_init(activity): remember the activity for
    // ANativeActivity_finish (x0 still holds activity).
    buf.bl_symbol("td_input_init");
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
      buf.add_imm(kStackPointerReg, kStackPointerReg, 16, true);
    }
    buf.bl_symbol(mangle_name(handler->qualified_name));
    buf.pop_fp_lr();
    buf.ret();
    buf.resolve_branches();
    buf.resolve_pools();
    wrapper.code_size = static_cast<uint32_t>(buf.size_bytes());
    wrapper.lines.push_back(LineRow{0, handler->range});
  }
  defined_symbols.insert(wrapper.symbol);
  emitted.push_back(std::move(wrapper));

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
    };
    const Forwarder kForwarders[] = {
        {"TieDirectActivity", "nativeOnPermissionResult",
         "td_on_permission_result"},
        {"TieDirectActivity", "nativeOnActivityResult",
         "td_on_activity_result"},
        {"TieDirectReceiver", "nativeOnBroadcast", "td_on_broadcast"},
    };
    for (const Forwarder& fwd : kForwarders) {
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
  {
    ElfSection cbs;
    cbs.name = ".data.rel.ro.tdinputcbs";
    cbs.type = kShtProgbits;
    cbs.flags = kShfAlloc | kShfWrite;
    cbs.align = 8;
    cbs.data.resize(16, 0);
    cbs.relocs.push_back(
        Reloc{0, kRelocAbs64, "td_on_input_queue_created", "", 0});
    cbs.relocs.push_back(
        Reloc{8, kRelocAbs64, "td_on_input_queue_destroyed", "", 0});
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
      vtable.relocs.push_back(
          Reloc{slot * 8, kRelocAbs64, target, "", 0});
      if (defined_symbols.find(target) == defined_symbols.end()) {
        undefined_symbols.insert(target);
      }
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
  {
    std::vector<uint32_t> cache_slot_ids;
    for (int32_t n = 0; n < TD_JNI_CACHE_COUNT; ++n) {
      cache_slot_ids.push_back(static_cast<uint32_t>(n));
    }
    for (uint32_t id : collect_jni_cache_site_ids(ir_)) {
      cache_slot_ids.push_back(id);
    }
    for (uint32_t id : cache_slot_ids) {
      const std::string pair[2] = {jni_class_slot_symbol(id),
                                   jni_method_slot_symbol(id)};
      for (const std::string& slot : pair) {
        ElfSection bss;
        bss.name = ".bss." + slot;
        bss.type = kShtNobits;
        bss.flags = kShfAlloc | kShfWrite;
        bss.align = 8;
        bss.is_nobits = true;
        bss.nobits_size = 8;
        sections.push_back(std::move(bss));
        symbols.push_back(ElfSymbol{slot, kStbGlobal, kSttObject,
                                    ".bss." + slot, 0, 8});
        defined_symbols.insert(slot);
      }
    }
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
  out.exported_symbols.push_back("ANativeActivity_onCreate");
  for (const IrFunction& fn : ir_.functions) {
    // 第 3 段 W4：生命周期覆写原生侧不编译，故不导出（符号不存在）。
    if (fn.is_lifecycle_override) continue;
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
