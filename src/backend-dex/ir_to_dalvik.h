// ir_to_dalvik.h -- IR -> Dalvik compiler (stage-3 W4).
//
// Compiles one IR function (a $code synthetic method, a lifecycle
// override, or an anonymous-class functional method) to Dalvik
// bytecode. Serves three consumers: $Code holder methods, W3 anon
// functional methods (replacing the return-void stubs), and lifecycle
// overrides (replacing the stubs, directly on TieDirectActivity).
//
// Register layout (design §3.4 / §4.1):
//   v0-v2   scratch (instruction lowering temporaries)
//   v3..    value registers (IR temps / locals, sequential; wide
//           values aligned to even pairs)
//   last    ins registers (params, `this` first for instance methods)
// Invoke: 35c when <= 5 args all < 16, else /range with a contiguous
// invoke area. 4-bit-format instructions are legalized via scratch
// moves when an operand is >= 16.
//
// Code layout: normal code first, handler blocks after, then the
// single-return epilogue (each IR Return becomes copy-to-return-slot
// + goto epilogue; exactly one return instruction per method).
// Try regions are partitioned into layout-contiguous runs, one
// DexTryItem per run. A Throw not covered by any try range and not in
// a handler block gets an implicit catch-all rethrow try (covering
// the normal-code range) + handler block (move-exception + throw),
// satisfying the emitter self-check (item 59) / verifier (item 128)
// while preserving the §3.5 JNI exception channel.
//
// Method/field/type/string references are recorded as fixups
// (DexRefFixup) on the CompiledMethod; build_ref_tables collects
// them, and a fill step patches the indices after the tables exist.
// Debug positions are monotonic-filtered (a position whose line is
// below the running max is skipped; emit_debug_info fails on
// backward lines).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "backend-dex/dex_try.h"  // DexTryItem (第 3 段 W4 拆出)
#include "binding/binding_table.h"
#include "common/diagnostics.h"
#include "ir/ir.h"

namespace tiedirect {

// 前置声明：DexRefTables 在 carrier_templates.h（其定义含
// DexRefFixup 的引用表；此处只用 const 引用，故前置声明足够，
// 避免与 carrier_templates.h 的循环引用）。
struct DexRefTables;

// One reference placeholder in `code`: the unit at `code_offset`
// holds the ref index, resolved after build_ref_tables.
struct DexRefFixup {
  enum class Kind { Method, Field, Type, String };
  Kind kind = Kind::Method;
  uint32_t code_offset = 0;  // index into code[] holding the ref index
  std::string class_desc;    // Method/Field: the class descriptor
  std::string name;          // Method/Field: member name
  std::string proto;         // Method: descriptor; Field: type descriptor
  std::string value;         // Type: type descriptor; String: content
};

// One compiled method body.
struct CompiledMethod {
  std::vector<uint16_t> code;
  uint16_t registers_size = 0;
  uint16_t ins_size = 0;
  uint16_t outs_size = 0;
  std::vector<DexTryItem> tries;
  std::vector<DexRefFixup> ref_fixups;
  // (code address, source line), monotonic in both (filtered).
  std::vector<std::pair<uint32_t, uint32_t>> debug_positions;
  bool ok = true;
};

// Enclosing DEX context for one compiled method (stage-3 D-INT-55):
// the carrier Activity that hosts a lifecycle override. All fields
// empty = no carrier context (plain $code / functional methods and
// tests that do not set it).
struct DexCodeContext {
  // 生命周期覆写 super 调用的 DEX 目标：载体 Activity 的直接父类
  // 二进制名，如 "android/app/NativeActivity"。生命周期覆写必须传；
  // 缺失时编译报错（TD-I-102），不静默发向源码父类的 invoke-super
  // （D-INT-55：源码父类 结绳.安卓.活动 在 DEX 里无 class_def，
  // ART 校验 onCreate 开头的 invoke-super 即失败）。
  std::string lifecycle_super_binary;
  // D-INT-56：活动类字段改写。activity_classes = 活动类链（点式，
  // 如 {"示例.语音演示.语音演示"}，含结绳父类链，不含 活动 本身）；
  // carrier_binary = 载体 Activity 的二进制名（斜杠，如
  // "com/example/ttsdemo/TieDirectActivity"）。字段引用的声明类在
  // 链内时，改写为载体类——活动类的字段已由 DEX 后端物化为载体
  // Activity 的实例字段（carrier_templates.cpp），而结绳活动类
  // 在 DEX 里无 class_def，字段引用指它时 ART 运行时解析失败。
  // 两字段都空 = 不改写（非活动类的 $code / 功能方法）。
  std::vector<std::string> activity_classes;
  std::string carrier_binary;
};

// Compile one IR function to Dalvik. `fn` is a $code method, a
// lifecycle override, or an anon functional method. `bindings`
// resolves binding method/field refs (may be null for tests that
// only use framework classes). On failure ok=false and diags carries
// TD-I-102 (or TD-D-107 for a missing descriptor).
// `context` (may be null) carries the carrier Activity info a
// lifecycle override needs; see DexCodeContext.
CompiledMethod compile_ir_to_dalvik(const IrFunction& fn,
                                    const IrModule& module,
                                    const BindingTable* bindings,
                                    Diagnostics& diags,
                                    const DexCodeContext* context = nullptr);

// Patch the ref fixups of a compiled method into `code` using the
// built tables. Returns false (with TD-D-109) when a ref is missing.
bool patch_compiled_refs(CompiledMethod& compiled,
                         const DexRefTables& tables, Diagnostics& diags,
                         const SourceRange& range);

}  // namespace tiedirect
