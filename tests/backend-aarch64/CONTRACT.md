# Backend-aarch64 / backend-dex / runtime — interface contract

What this route assumes about its inputs, and what it guarantees about
its outputs. The authoritative IR definition is `src/ir/ir.h` plus the
emission conventions of `src/ir/ir_builder.cpp` (read 2026-12-01); this
file records the subset the backend actually relies on, so a change on
either side has one place to check.

## Inputs the backend consumes

### IR module (`IrModule`, `src/ir/ir.h`)

- `module_name`, `files` (source file paths, index 0 = first file),
  `string_table` (deduped UTF-8 strings, id = index),
  `classes`, `functions`, `globals`, `binding_refs` (ignored in stage 1).
- `IrClass.qualified_name`, `base_name` (may name a class **not** in this
  module, e.g. the builtin `活动`: that is an empty base prefix — no
  inherited fields, no vtable prefix — exactly as `ir_builder`
  `build_class` treats it), `fields` (`IrField{name, type, is_static}`),
  `methods` (the class's **own** methods only, `IrMethodInfo{name,
  signature, vtable_slot, is_static}`; base methods are not listed),
  `events` (`IrEventInfo{name, number, handler_name}`).
- `IrFunction.qualified_name`, `class_name`, `signature`, `params`
  (`IrParam{name, type, slot}`; for instance methods `params[0]` is
  `this`, slot 0, named `本对象`), `locals` (`IrLocal{name, type,
  slot}`), `blocks` (`IrBasicBlock{id, instructions, range}`),
  `is_event_handler`, `is_init`. There is **no** `is_exported` flag:
  every IR function is emitted as a global symbol.
- `IrGlobal.qualified_name`, `type`. There is **no** constant
  initializer: every global is emitted as `.bss`.
- `IrSignature.return_type`, `params` (**excluding** implicit `this`),
  `has_this`, `this_type`, `is_static`, `name`, `qualified_name`.
- `IrValue`: `Temp{id, type}`, `ConstInt{int_value, type}`,
  `ConstFloat{float_value, type}`, `ConstBool{bool_value}`,
  `ConstNull`, `StringLit{id}`, `GlobalRef{name}` (the symbol address
  itself), `Param{id, type}`, `Slot`. `IrValue::to_string()` and the
  free functions declared in `ir.h` (`ir_type_from`,
  `ir_signature_from`, `ir_op_is_terminator`, `IrType::operator==` /
  `to_string` / `ir_name`, `IrSignature::to_string`) are **declared but
  never defined** (ir lane incomplete as of 2026-12-01); the backend
  never calls them and compares types by `kind`/fields only.

### Instruction shapes the backend relies on (ir_builder conventions)

- Entry block: one `StoreLocal(slot, Param{id=slot})` per parameter,
  in order. The backend also stores parameters in its own prologue;
  the two stores are idempotent.
- `Jump`: `operands[0]` = `ConstInt` target block id. `Branch`:
  operands `[cond Temp, then ConstInt, else ConstInt]`.
- `Call`: `symbol` = `"Class.method"` qualified name, operands = args
  only. `CallVirtual`: `slot` = vtable slot, `symbol` = method name,
  operands = `[receiver, args...]` (a `CheckNull` precedes it).
- `CallBuiltin`: `symbol` = builtin name (e.g. `"td_print"`),
  signature from HIR. `CallNative`: `symbol` = runtime symbol (e.g.
  `td_string_from_utf8`, `td_event_register`, `td_event_fire`).
  `CallBinding`: `symbol` = binding id (`"bind<N>:<member>"`) — stage 2.
- String literals are **not** `ConstString` instructions:
  `string_value()` emits `CallNative td_string_from_utf8(table_id)`
  with an i32 `ConstInt` operand. `ConstString` is still supported
  defensively (immediate in `operands[0]` when present, else in
  `result`); `ConstInt` likewise.
- `LoadField`/`StoreField`: `operands[0]` = object, `field_name`,
  `class_name` = declaring class. `Alloc`: `class_name` = target
  class. `NewArray`: `operands[0]` = length `ConstInt`,
  `result.type.element` = element type. `LoadElem`: `[array, index]`;
  `StoreElem`: `[array, index, value]`; `ArrayLen`: `[array]`.
- `CheckNull`: `operands[0]` = value. `CheckBounds`: operands `[index,
  array]`. `CheckCast`: `operands[0]` = value, `class_name` = target,
  **no result**. `IsInstance`: result bool temp, `operands[0]` =
  value, `class_name` = target. `Conv`: `operands[0]` = value, result
  temp of the target type.
- `LoadLocal`/`StoreLocal` use `instr.slot`. `LoadStatic`/`StoreStatic`
  use `instr.symbol` = qualified name (`"<class>.<field>"`).
- `RegisterEvent` lowers to `CallNative td_event_register` with
  operands `[target, class_text, event_number ConstInt, fn_ptr
  GlobalRef]`, signature params `{i64, text, i32, ptr}`, return void.
  `TriggerEvent` lowers to `CallNative td_event_fire` returning i64.
  `Subscribe` lowers to `Nop`. Fall-off-the-end of a non-void
  function is `Unreachable`.
- Never emitted by this ir_builder (backend reports TD-N-201 if seen):
  `LoadStatic`/`StoreStatic` are emitted only by hand-written IR in
  stage 1; `Shl`/`Shr`, `Xor`, `Box`/`Unbox` are never emitted.

### Diagnostics

`Diagnostics` is the provisional one from `src/sema/ast.h` (arrives via
`ir/ir.h`), **not** `src/common/diagnostics.h` — see DEVIATIONS.md
D-BE-5. Its API: `report(level, code, message, range, hint="")`,
`error(code, message, range, file_path="")`, `has_errors()`,
`error_count()`, `first_error()` returning `const Diagnostic*`,
`items()` is `all()`. `Diagnostic` has no `hint` field.

### Binding table

Held as a forward-declared `const BindingTable*` and **may be null**.
Stage 1 performs no binding queries; `CallBinding` is a TD-N-201
diagnostic. The backend never includes `binding/` or `common/` headers
(D-BE-5).

## Outputs the backend guarantees

### `AArch64Backend::emit_object()` → `ObjectFile{bytes, exported_symbols}`

- One ET_REL, EM_AARCH64 (183), ELF64 little-endian object per module.
- Per-function `.text.<mangled>` sections (16-byte aligned); every IR
  function is a global `STT_FUNC` symbol, mangled as `td_` + the
  qualified name with `.` → `__` and every other non-alphanumeric byte
  → `_XX` (uppercase hex of the UTF-8 byte). Chinese method names never
  enter the symbol table raw (design §4.6).
- `.data.rel.ro.<class>.vtable`: one 8-byte ABS64 slot per vtable slot,
  base chain walked base-first, overrides replace the base slot, holes
  → null pointer. Slot order is the `vtable_slot` order from
  `IrClass.methods`.
- `.rodata.str`: module string table, UTF-8 + NUL per string, in table
  order. `.data.rel.ro.tdstrtab` (only when the module has strings):
  `__td_string_table_count` (i64) followed by `__td_string_table`,
  one `{data ptr, len}` entry per string id (data via ABS64 reloc into
  `.rodata.str`). D-INT-24: pointer tables live in `.data.rel.ro`
  (SHF_WRITE); a `.rodata` copy would TEXTREL the linked `.so` and
  Android refuses to load it (lld refuses to link it at all).
- Globals and static class fields: `.bss.<mangled>` sections, size /
  alignment from the type. No `.data` globals in stage 1 (no constant
  initializer exists in the IR).
- `.debug_line` (real line program, one sequence per function anchored
  by `DW_LNE_set_address`), `.debug_info` (minimal: one CU + one
  subprogram DIE per function, no variable/type DIEs), `.eh_frame`
  (one FDE per function; CIE v1, augmentation `"zR"`, aug data `0x1b`),
  `.comment` = `TieDirect 0.1-stage1`, `.symtab` / `.strtab` /
  `.shstrtab`. No plain `.text` section exists.
- Relocations used: `R_AARCH64_CALL26` (calls), `R_AARCH64_ADR_PREL_PG_HI21`
  + `R_AARCH64_ADD_ABS_LO12_NC` (adrp/add pairs, always against a
  **section** symbol — see D-BE-6), `R_AARCH64_ABS64` (vtable slots,
  string-table entries, `.debug_info` low_pc), `R_AARCH64_PREL32`
  (`.eh_frame` FDE initial_location).
- On any diagnostic error the returned `ObjectFile` is empty
  (fail-closed); the caller must check `diags.has_errors()`.
- The object links into a shared object with `aarch64-linux-gnu-gcc
  -shared` together with the runtime (verified by
  `tests/backend-aarch64/run_tests.py`).

### Entry wrapper

`emit_object()` additionally synthesizes an exported
`ANativeActivity_onCreate(activity: ptr, saved: ptr, savedSize: i64)
-> void` (AAPCS64: x0/x1/x2). Handler lookup: the class events table
first (event named `创建完毕` → `handler_name`), falling back to the
first IR function whose name contains `创建完毕`. The owner class is
the event's class, else the longest class name that prefixes the
handler name, else the module's first class. The wrapper allocates an
instance of the owner class (`td_alloc(object_size)`, vtable pointer
stored at offset 0) and calls the handler with the instance as `this`
(or with no arguments when the handler is static). If no 创建完毕
function exists, the backend reports **TD-N-301** and emits nothing —
there is no silent fallback (the D route guarantees the handler
exists). The activity/saved/savedSize arguments are received but not
forwarded into IR in stage 1. No `main`, `JNI_OnLoad` or
`__td_init_all` is synthesized (packaging/runtime ownership).

### Runtime contract (`src/runtime/td_runtime.h`, C)

- `td_alloc(size: i64): ptr` — malloc wrapper, **NULL on failure**
  (task contract; design §4.7 says never-null — see D-BE-3).
- `td_print(text: const TdString*)` — prints the object's UTF-8 bytes
  + newline; NULL prints an empty line. Android: logcat
  (`__android_log_print`, tag `TieDirect`); host: stdout.
- `td_string_from_utf8(table_id: i32): TdString*` — looks up
  `__td_string_table[table_id]` (weak symbols: a module without
  strings links fine), builds a `TdString{vtable=NULL, len, data}`
  **without copying** (data points at `.rodata.str`). NULL on a bad
  table id / missing table; panics on allocation failure.
- `td_array_new(elem_size: i64, len: i64): TdArray*` — allocates
  `16 + elem_size*len`, zero-initialized elements, vtable NULL, NULL
  on failure. Array object layout: vtable + len i64 + elements inline
  at offset 16.
- `td_string_concat(a, b): TdString*` (fresh allocation),
  `td_strlen` / `td_strcmp` (minimal helpers),
  `td_event_register(handle, class, event_no, fn_ptr)` /
  `td_event_fire(handle, event_no, args): i64` — stage-1 stubs (no-op /
  return 0; real dispatch lands with the event model in stage 2).
- `td_panic_null/bounds/cast/div_zero/alloc(file_id: i32, line: i32)` —
  trap functions: log `file <id>:<line>` and `abort()`.
  `td_last_jni_error()` / `td_set_last_jni_error()` — thread-local
  (`_Thread_local`) JNI error code.
- `TdString{vtable, len: i64, data: const char*}`;
  `TdArray{vtable, len: i64, elems[]}`;
  `TdStringEntry{data, len}`.

### DEX stub (`DexBackend::emit_dex()`)

Reports **TD-N-401** ("DEX 后端第 2 阶段交付，暂不支持") and returns
an empty `DexFile`. Stage-1 `build-apk` contains no `.dex` and the
stub never leaves an empty-DEX placeholder behind.

## Diagnostic codes (domain TD-N-*)

| Code | Meaning |
| ---- | ------- |
| TD-N-201 | Unsupported IR form (CallBinding, Shl/Shr, Xor, Box/Unbox, non-power-of-2 element size, …) |
| TD-N-202 | Alloc of a non-class type |
| TD-N-203 | Unknown class |
| TD-N-204 | Unknown field / superclass / static field |
| TD-N-205 | Bad slot |
| TD-N-207 | Branch / literal-pool range |
| TD-N-208 | Cyclic class hierarchy |
| TD-N-301 | Missing 创建完毕 handler (no entry wrapper) |
| TD-N-302 | Handler needs an instance but the module has no class |
| TD-N-401 | DEX backend stub (stage 2) |

## What the backend does NOT do (stage 1)

- No `main` / `JNI_OnLoad` / `__td_init_all` synthesis.
- No GOT-based addressing: all cross-section references are
  section-relative (D-BE-6); an external `GlobalRef` (another TU)
  still uses the symbol form and needs a GOT load in stage 2.
- No multi-TU string-table merge: two modules emitting
  `__td_string_table` would collide at link time (strong global).
- No JNI cache-slot `.bss` emission: `jni_calls` addresses the slots
  through `.bss.__td_jni_class_<id>` / `.bss.__td_jni_method_<id>`
  sections, but the backend does not emit those sections yet (no
  `CallBinding` exists in stage 1) — see D-BE-12.
- No `IsInstance`/`CheckCast` visibility outside the module: the
  vtable-pointer compare chain covers the target class and all
  in-module subclasses only.
