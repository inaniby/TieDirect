// Test-only shim for the W6 `src/ir/` IR API (design STAGE1-DESIGN.md
// §1.2.6, §3.2-§3.4). Interface frozen from the design doc plus the
// stage-1 backend task's instruction list (ConstInt/ConstString/Add/Sub/
// Mul/Div/Eq/Ne/Lt/LoadField/StoreField/LoadLocal/StoreLocal/Alloc/Call/
// CallVirtual/CallBuiltin/Jump/Branch/Return).
//
// DELETE this directory once `src/ir/ir.h` exists and point the test
// builds at the real header instead (see tests/backend-aarch64/
// run_tests.py: it prefers src/ir when present). This shim implements
// exactly the surface the AArch64 backend consumes and nothing more.
// If the real W6 header differs, the backend (not this shim) is the
// place to adapt; the differences must be registered in
// tests/backend-aarch64/DEVIATIONS.md.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

// STAGE1-DESIGN.md §3.1: kIrVersion = 1; changing the instruction set
// requires a version bump and a sync of both backends + verifier + printer.
inline constexpr int kIrVersion = 1;

// ---------------------------------------------------------------- types
// STAGE1-DESIGN.md §3.2: IRType is a structured value, not a string.
enum class IrTypeKind : uint8_t {
  Void,
  Bool,
  I8,
  I16,
  I32,
  I64,
  U8,
  U16,
  U32,
  U64,
  F32,
  F64,
  Text,    // string reference (an object reference, §4.4)
  Array,   // element type in `elem`
  Class,   // class reference: qualified_name
  Ptr,     // bare pointer (JNI / runtime internal only)
  Task,    // Task<T>: stage-4 coroutine placeholder, never generated in S1
  Object,  // root object type
};

struct IrType {
  IrTypeKind kind = IrTypeKind::Void;
  bool nullable = false;  // `?` suffix; null only allowed for nullable types
  const IrType* elem = nullptr;  // Array / Task element (or result) type
  std::string qualified_name;    // Class: qualified name, e.g. "示例.应用.主窗口"

  bool is_integer() const {
    switch (kind) {
      case IrTypeKind::I8:
      case IrTypeKind::I16:
      case IrTypeKind::I32:
      case IrTypeKind::I64:
      case IrTypeKind::U8:
      case IrTypeKind::U16:
      case IrTypeKind::U32:
      case IrTypeKind::U64:
        return true;
      default:
        return false;
    }
  }
  bool is_signed_integer() const {
    switch (kind) {
      case IrTypeKind::I8:
      case IrTypeKind::I16:
      case IrTypeKind::I32:
      case IrTypeKind::I64:
        return true;
      default:
        return false;
    }
  }
  bool is_float() const { return kind == IrTypeKind::F32 || kind == IrTypeKind::F64; }
  bool is_bool() const { return kind == IrTypeKind::Bool; }
  // Pointer-sized reference types (object refs, text, arrays, bare ptrs).
  bool is_reference() const {
    switch (kind) {
      case IrTypeKind::Text:
      case IrTypeKind::Array:
      case IrTypeKind::Class:
      case IrTypeKind::Ptr:
      case IrTypeKind::Task:
      case IrTypeKind::Object:
        return true;
      default:
        return false;
    }
  }
  // Storage size in bytes (stage-1 frame slots are uniformly 8 bytes, but
  // field layout and load/store widths use the natural size).
  uint32_t size_bytes() const {
    switch (kind) {
      case IrTypeKind::Void:
        return 0;
      case IrTypeKind::Bool:
      case IrTypeKind::I8:
      case IrTypeKind::U8:
        return 1;
      case IrTypeKind::I16:
      case IrTypeKind::U16:
        return 2;
      case IrTypeKind::I32:
      case IrTypeKind::U32:
      case IrTypeKind::F32:
        return 4;
      default:
        return 8;
    }
  }
  uint32_t alignment() const {
    switch (kind) {
      case IrTypeKind::Void:
        return 1;
      default:
        return size_bytes();
    }
  }
};

// STAGE1-DESIGN.md §3.2: every call site carries the full signature.
struct IrSignature {
  IrType ret;
  std::vector<IrType> params;  // formal parameter types (not incl. implicit this)
  bool has_this = false;       // instance method: implicit this, type in this_ty
  IrType this_ty;              // valid when has_this
  bool is_static = false;
  bool is_varargs = false;  // bound method: Java varargs (last param is array)
};

// STAGE1-DESIGN.md §3.5: source location, four fields. Columns count
// Unicode code points. line == 0 marks a synthetic node with no syntax
// home (design reserves file_id == 0 for that purpose; this shim keeps
// file_id 0-based into IrModule::files and uses line == 0 as the
// synthetic marker so that files[0] stays a real file, matching the
// §3.6 .tir example "; file 0 = ...". See DEVIATIONS.md D-BE-1).
struct IrSourceLoc {
  uint32_t file_id = 0;  // index into IrModule::files
  uint32_t line = 0;     // 1-based line; 0 = synthetic (no location)
  uint32_t col = 0;      // 1-based column, code points
  uint32_t end_col = 0;  // same-line end column; 0 for multi-line nodes
  bool has_location() const { return line != 0; }
};

// ---------------------------------------------------------------- values
// STAGE1-DESIGN.md §3.3 (b): operands are Temp / Const / StringLit /
// GlobalRef. Single-assignment temporaries %tN, numbered in generation
// order, never reused.
enum class IrValueKind : uint8_t {
  Temp,
  ConstInt,
  ConstFloat,
  ConstBool,
  ConstNull,
  StringLit,
  GlobalRef,
};

struct IrValue {
  IrValueKind kind = IrValueKind::Temp;
  uint32_t temp_id = 0;        // Temp
  int64_t int_value = 0;       // ConstInt (bit pattern for the type width)
  double float_value = 0.0;    // ConstFloat
  bool bool_value = false;     // ConstBool
  uint32_t string_id = 0;      // StringLit: index into IrModule::string_table
  std::string global_name;     // GlobalRef: qualified name
  IrType type;                 // static type of the value (always present)

  static IrValue Temp(uint32_t id, IrType ty) {
    IrValue v;
    v.kind = IrValueKind::Temp;
    v.temp_id = id;
    v.type = ty;
    return v;
  }
  static IrValue ConstInt(int64_t value, IrType ty) {
    IrValue v;
    v.kind = IrValueKind::ConstInt;
    v.int_value = value;
    v.type = ty;
    return v;
  }
  static IrValue ConstFloat(double value, IrType ty) {
    IrValue v;
    v.kind = IrValueKind::ConstFloat;
    v.float_value = value;
    v.type = ty;
    return v;
  }
  static IrValue ConstBool(bool value) {
    IrValue v;
    v.kind = IrValueKind::ConstBool;
    v.bool_value = value;
    v.type = IrType{IrTypeKind::Bool};
    return v;
  }
  static IrValue ConstNull(IrType ty) {
    IrValue v;
    v.kind = IrValueKind::ConstNull;
    v.type = ty;
    return v;
  }
  static IrValue StringLit(uint32_t id) {
    IrValue v;
    v.kind = IrValueKind::StringLit;
    v.string_id = id;
    v.type = IrType{IrTypeKind::Text};
    return v;
  }
  static IrValue GlobalRef(const std::string& name, IrType ty) {
    IrValue v;
    v.kind = IrValueKind::GlobalRef;
    v.global_name = name;
    v.type = ty;
    return v;
  }
};

// ----------------------------------------------------------- instructions
// Stage-1 backend instruction list (parent task). Maps onto design §3.3:
// ConstInt -> IRConst, ConstString -> IRStringLit, Add/Sub/Mul/Div ->
// binop, Eq/Ne/Lt -> cmp, LoadField/StoreField, LoadLocal/StoreLocal,
// Alloc -> new_obj, Call -> call, CallVirtual -> call_virt,
// CallBuiltin -> call_native, Jump -> br, Branch -> cond_br,
// Return -> return. Anything the real IR adds later is a backend error
// (TD-N-201) until isel grows a case for it.
enum class IrOp : uint16_t {
  ConstInt,
  ConstString,
  Add,
  Sub,
  Mul,
  Div,
  Eq,
  Ne,
  Lt,
  LoadField,
  StoreField,
  LoadLocal,
  StoreLocal,
  Alloc,
  Call,
  CallVirtual,
  CallBuiltin,
  Jump,
  Branch,
  Return,
};

struct IrInstruction {
  IrOp op;
  // Definition target (single-assignment temp). Absent for stores,
  // jumps, void calls and void returns.
  bool has_result = false;
  uint32_t result_id = 0;
  IrType result_type;
  std::vector<IrValue> operands;
  // Call / CallVirtual / CallBuiltin: the complete signature (§3.1 rule 3).
  IrSignature call_signature;
  bool has_call_signature = false;
  // Call: callee qualified name. CallBuiltin: runtime symbol name
  // (e.g. "td_print", passed through unmangled).
  std::string symbol;
  // LoadField / StoreField: field name (offset resolved from the class
  // layout by the backend, §4.4).
  std::string field_name;
  // CallVirtual: vtable slot.
  uint32_t slot = 0;
  // LoadLocal / StoreLocal: combined frame slot index. Params occupy
  // slots 0..P-1 (in IrFunction::params order), locals follow in
  // IrFunction::locals order ("parameters are slots", §3.4 rule 3).
  uint32_t local_slot = 0;
  // Jump: target block. Branch: then-target (else-target in else_block).
  uint32_t target_block = 0;
  uint32_t else_block = 0;
  IrSourceLoc loc;  // §3.5, source of DWARF .debug_line
};

// ------------------------------------------------------------- functions
struct IrBasicBlock {
  uint32_t id = 0;  // bb0, bb1, ... in generation order
  std::vector<IrInstruction> instructions;  // last one is a terminator
  IrSourceLoc loc;                          // first instruction's location
};

struct IrParam {
  std::string name;
  IrType type;
  // params[0] is `this` for instance methods (§3.3 (a)).
};

struct IrLocal {
  std::string name;
  IrType type;
  bool survives_await = false;  // stage-4 coroutine use; always false in S1
};

struct IrFunction {
  std::string name;  // qualified, e.g. "示例.应用.主窗口.创建完毕"
  IrSignature signature;
  std::vector<IrParam> params;  // [0] is this (instance methods)
  std::vector<IrLocal> locals;
  std::vector<IrBasicBlock> blocks;  // blocks[0] is the entry block
  std::string owner_class;           // empty = top-level function
  bool is_exported = true;           // false = internal (local ELF symbol)
  bool is_event_handler = false;     // lowered event block (§3.8 #2)
  IrSourceLoc loc;                   // declaration location
};

struct IrField {
  std::string name;
  IrType type;
  bool is_static = false;
  // Initial values live in the `创建` lowering sequence, not here (§3.8 #5).
};

struct IrClass {
  std::string qualified_name;
  std::string super_name;  // empty = root object
  std::vector<IrField> fields;
  // Vtable slot order (§4.4): base-class methods first, subclass additions
  // after; an override keeps its parent's slot. Method qualified names.
  std::vector<std::string> vtable;
  IrSourceLoc loc;
};

struct IrGlobal {
  std::string name;  // qualified name
  IrType type;
  bool has_const_init = false;
  int64_t const_int = 0;
  double const_float = 0.0;
};

// STAGE1-DESIGN.md §3.2: one compilation unit's whole IR. Classes and
// functions are sorted by qualified name for deterministic output.
struct IrModule {
  std::string module_name;  // project / package prefix, e.g. "示例.应用"
  std::vector<IrClass> classes;      // sorted by qualified name
  std::vector<IrFunction> functions;  // sorted by qualified name
  std::vector<IrGlobal> globals;
  // String literal table: id -> UTF-8 bytes (length is the byte count;
  // the NUL terminator is a backend emission detail, not stored here).
  // Deduplicated by content (§3.8 #6).
  std::vector<std::string> string_table;
  // Source file table: file_id -> project-relative path.
  std::vector<std::string> files;
};

}  // namespace tiedirect
