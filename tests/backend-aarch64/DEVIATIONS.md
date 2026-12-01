# Deviation register — backend-aarch64 / backend-dex / runtime

Deviations from `docs/TIEC-DIRECT-COMPILER-DESIGN.md` and
`stage1/STAGE1-DESIGN.md`, plus cross-lane conflicts found while
porting to the real IR. Newest first within each group.

## New deviations found during implementation (2026-12-01)

### D-BE-6 — adrp must target section symbols for PIC (fixed)

`R_AARCH64_ADR_PREL_PG_HI21` against a **global, preemptible** symbol
is rejected by `ld` when linking a shared object ("can not be used
when making a shared object; recompile with -fPIC"). Three call sites
used `CodeBuffer::adrp_add_symbol` against global symbols:

- `GlobalRef` values (handler function pointers) → now addressed
  through `.text.<mangled>` when the function is in this module
  (`load_function_address` in `isel.cpp`); an external `GlobalRef`
  (another TU) still uses the symbol form — a GOT load
  (`ADR_GOT_PAGE` / `LD64_GOT_LO12_NC`) is stage-2 work.
- `LoadStatic` / `StoreStatic` → now addressed through the field's
  section from `IselContext.global_sections` (`.bss.<mangled>`,
  `load_static_address` in `isel.cpp`); unknown symbol → TD-N-204.
- JNI cache slots (`__td_jni_class_<id>` / `__td_jni_method_<id>`) →
  now addressed through `.bss.<slot>` sections in `jni_calls.cpp`.

Found by the `.so` link check in `run_tests.py` (the `读静态` test
function was the first failure). `adrp_add_symbol` remains only for
the external-`GlobalRef` fallback.

### D-BE-7 — SP moves are ADD, not ORR; `mov_sp_from_fp` word (fixed)

- `CodeBuffer::mov_reg` emitted `orr rd, xzr, rn` unconditionally.
  With `rn == 31` (SP) that reads **XZR**, not SP: the function
  prologue's `mov x29, sp` silently became `mov x29, xzr`, so every
  frame-relative access faulted (`stur x0, [x29, #-8]` at address
  -8). `mov_reg` now emits `ADD #0` (`0x91000000` / `0x11000000`
  base) when either operand is SP.
- `mov_sp_from_fp` hardcoded `0x910003FF`, which is `add sp, sp, #0`
  (a no-op: Rn is bits[9:5] and `0x3FF` puts 31 there instead of 29).
  Correct word for `add sp, x29, #0` is `0x910003BF`. Both words were
  re-verified against `aarch64-linux-gnu-as` and are covered by
  encoder checks in `test_backend.cpp`.
- Found by the qemu harness segfaulting in `ANativeActivity_onCreate`.

### D-BE-8 — `.debug_line` unit_length double-counted (fixed)

`dwarf.cpp` computed `unit_length = 2 + 4 + header.size() +
program.size()`, but `header.size()` already includes the 2-byte
version and the 4-byte `header_length` field. readelf rejected the
section ("The length field (0x170) in the debug_line header is wrong
- the section is too small"). Now `unit_length = header.size() +
program.size()`. `.debug_info` was already correct (its components
are counted individually).

### D-BE-9 — `.eh_frame` FDE CIE pointer off by 4 (fixed)

`dwarf.cpp` wrote the FDE `CIE_pointer` as `fde_start + 8 -
cie_start`; the field sits 4 bytes after the FDE length word, so the
correct value is `fde_start + 4 - cie_start`. readelf reported
`cie=invalid` and garbage pc ranges for every FDE, and `ld` refused
to build `.eh_frame_hdr` for the shared object. Now fixed; readelf
`--debug-dump=frames` parses cleanly.

### D-BE-10 — missing superclass is an empty base prefix (fixed)

The backend reported TD-N-204 when a class's `base_name` was not in
the module. `ir_builder` `build_class` treats a missing base as an
empty prefix (builtin classes such as `活动` live in another module).
The backend now matches: a missing base contributes no fields and no
vtable prefix. A genuinely cyclic hierarchy still reports TD-N-208.

### D-BE-11 — `frame_size` excludes the FP/LR push (convention)

`compute_frame_layout` counts only locals + spill slots + outgoing
stack args, 16-byte aligned. The 16-byte FP/LR push (`stp x29, x30,
[sp, #-16]!`) is separate and is **not** included in `frame_size`.
Total stack use of a framed function is `frame_size + 16`.

### D-BE-12 — JNI cache-slot `.bss` sections not emitted yet (open)

`jni_calls` addresses the per-site cache slots through
`.bss.__td_jni_class_<id>` / `.bss.__td_jni_method_<id>` sections,
but `AArch64Backend` does not emit those sections: no `CallBinding`
exists in stage 1, so no call site ever needs them. When
`call_binding` lands (stage 2), the backend must emit one 8-byte
`.bss` section per call site (or the link fails on an undefined
section symbol). The emitter itself is tested (`test_jni`).

### D-BE-13 — `.debug_info` is minimal; `.eh_frame` is minimal (as specified)

`.debug_info` carries one CU + one subprogram DIE per function (name,
decl file/line, low_pc, high_pc, external flag); no variable or type
DIEs. `.eh_frame` carries one CIE + one FDE per function with a
hand-written CFI program (def_cfa sp, def_cfa_offset 16, def_cfa x29,
offsets for x29/x30); no LSDA, no personality routine. Both parse
cleanly under readelf.

## Deviations recorded before this session (kept, verified)

### D-BE-1 (revised) — no synthetic-location marker in `SourceRange`

The real `SourceRange` (sema/ast.h) has no `file_id == 0` synthetic
marker (design §3.5); line defaults to 1. The backend treats every
range as real. `.debug_line` uses `row.loc.begin.file + 1` (DWARF
1-based) and `row.loc.begin.line`.

### D-BE-5 (blocking, cross-lane) — header conflict: provisional sema types

`src/sema/ast.h` is an explicitly provisional placeholder that defines
`SourceLoc` / `SourceRange` / `Diagnostic` / `Diagnostics` /
`TypeRef` / `SourceFile` a second time, duplicating `src/common/*`
(and `src/binding/descriptor.h` defines a third `TypeRef`). Any TU
including both `ir/ir.h` and `common/diagnostics.h` (or
`binding_table.h`, which includes it) fails to compile with
redefinition errors. Until the sema lane deletes the provisional
definitions (as `ast.h`'s own header comment prescribes now that
`src/common` has landed), this backend **never includes** `binding/`
or `common/` headers: `BindingTable` is held as a forward-declared
pointer (may be null; stage 1 performs no binding queries) and
`Diagnostics` is the sema-provisional one arriving via `ir/ir.h`
(`first_error()` returns a pointer, `items()` is `all()`, no `hint`
field, no `to_json()` / `set_file_path()` / `truncate_to()`).
**The parent orchestrator must get the sema lane to delete the
provisional definitions.** This affects every integrator, not just
this route.

### C++17, not the design's C++20

Parent task overrides design A-N4: the implementation language is
C++17. No C++20 feature is used.

### D-BE-3 — `td_alloc` returns NULL on failure

Task contract overrides design §4.7 ("失败即 `td_panic_alloc`，不返
回空指针"). `Alloc` inserts no null check; IR lowering must insert
explicit checks (future op). `td_string_from_utf8` still panics on
allocation failure (keeps the old behaviour for string construction)
but returns NULL on a bad table id / missing table.

### String-table contract

`td_string_from_utf8` takes `int32_t table_id` (design §4.7 /
ir_builder), not a pointer. The backend emits `__td_string_table`
(`{data ptr, len}` entries) + `__td_string_table_count` in
`.data.rel.ro.tdstrtab` (D-INT-24: moved out of `.rodata.tdstrtab` —
ABS64 pointers in a read-only section TEXTREL the `.so`); the runtime
declares both **weak** so a module without strings still links. **Multi-TU limitation**: two modules
emitting `__td_string_table` would collide at link time (strong
global); single-module in stage 1, needs a merge strategy in stage 2.

### `td_print` takes `const TdString*`

The IR passes the text object, not `const char*`; `td_print` prints
the object's bytes + newline. `td_print` is absent from design §4.7
(it is a `CallBuiltin`, §3.8 文本.输出). Host fallback writes to
**stdout** (not stderr) so the greeting console form can check stdout;
the Android path uses logcat.

### Entry wrapper (task vs design §4.8)

`ANativeActivity_onCreate` is generated by the backend (task), not
"provided by the runtime library" (§4.8). Activity/saved/savedSize
are received but not forwarded into IR in stage 1. Owner class =
event's class, else longest prefix-matching class, else `classes[0]`;
handler lookup = events table first (event `创建完毕` →
`handler_name`), then first function whose name contains `创建完毕`.
No `main` synthesis and no `JNI_OnLoad` / `__td_init_all` in the
backend (packaging/runtime ownership; open item for the D route).

### All IR functions are exported

The real `IrFunction` has no `is_exported` flag, so every function is
a global symbol. `__td_init` functions, if present, are therefore
also global (they are link roots per §4.8).

### All globals are `.bss`

The real `IrGlobal` has no constant initializer, so design §4.3
`.data` globals cannot be expressed yet. Static class fields are
emitted as `.bss` globals named `"<class>.<field>"`.

### Vtable derivation

Derived from `IrClass.methods` (own methods only, `vtable_slot`
ordering, base chain walked base-first, overrides replace, holes →
null pointer) — not from a vtable list (which does not exist in the
real IR). Target symbol = method `signature.qualified_name`.

### `IsInstance` / `CheckCast` as vtable-pointer compare chains

Over the target class + all in-module subclasses; null is not an
instance (`IsInstance` → false) but a null cast is allowed
(`CheckCast` → success). Out-of-module subclasses are invisible to
the chain (stage-1 single-module limitation).

### `CheckBounds` uses an unsigned compare

A negative i32 index zero-extends to a huge u64 and traps.

### `LoadElem` / `StoreElem`

Base = object + 16 with `add` + shifted register (`add_reg_lsl`);
non-power-of-2 element sizes → TD-N-201 (all stage-1 scalar element
types are 1/2/4/8). I32 element loads are sign-extending (`ldrsw`)
so the full x register holds a valid temp.

### `Conv`

int→bool and float→bool use a zero test with branches (no integer
csel); int→int widening uses `sxt*`/`uxt*`, narrowing uses `sxt*`/
`uxt*` to the destination width's semantics.

### `Alloc` covers `new_obj` only

Array allocation is `NewArray` → `td_array_new(elem_size, len)`.

### Regalloc (design §4.2, C-N35)

Linear scan; only temporaries enter registers, locals always live in
the frame; int pool x9–x15, float pool v16–v23; call sites truncate
intervals (cross-call temporaries spill); spill the latest-ending
interval; parameters are moved into slots at entry; return value
moved to x0/d0 at exit. x16/x17 are reserved as spill-reload scratch
and never allocated (in addition to the design's x9–x15 pool); float
spill scratch is d0/d1, except inside `move_call_args` where it is
v16 (float arguments already placed in d0–d7 must not be clobbered).
x18 (platform register) is never allocated or used.

### Leaf-frame omission

Applies only when `frame_size == 0` (pure register leaf); otherwise a
full FP/LR frame is built even for leaves (design permits omitting,
does not require it).

### JNI (stage-1 scope)

Static-call dispatch only wires void/int/object shapes; other static
returns fall back to the object form (to refine when `call_binding`
lands). JNI exception code is the generic `1` (no
Java-exception→code mapping table in stage 1).

### String / array object vtables are NULL in stage 1

No virtual dispatch on strings or arrays yet.

### Symbol mangling

`td_` prefix; alnum/`_` kept; `.` → `__`; other bytes → `_XX`
uppercase hex of the UTF-8 byte.

### Frame layout

Locals + spill slots are 8-byte slots below FP (slot i at `[x29,
#-8-8i]`); outgoing args at the bottom of the frame (`[sp,
#frame_size-outgoing+off]`).

### Undefined IR free functions

The backend never calls the IR free functions that are declared but
never defined anywhere (`ir_type_from`, `ir_signature_from`,
`ir_op_is_terminator`, `IrType::operator==` / `to_string` /
`ir_name`, `IrValue::to_string`, `IrSignature::to_string`).

## Encoder ground truth (verified against `aarch64-linux-gnu-as`)

- `movz x9,#0xdef0` = `0xD29BDE09`; `movk x9,#0x9abc lsl#16` =
  `0xF2B35789`; `#0x5678 lsl#32` = `0xF2CACF09`; `#0x1234 lsl#48` =
  `0xF2E24689`; `ldr x17,[x16,#48]` = `0xF9401A11`.
- `msub x0,x1,x2,x3` = `0x9B028C20`, `msub w` = `0x1B028C20`; `mvn x0,x1`
  = `0xAA2103E0`, `mvn w` = `0x2A2103E0`; `sxtw x0,w1` = `0x93407C20`;
  `sxtb x0,w1` = `0x93401C20`, `sxtb w0,w1` = `0x13001C20`; `uxtb w0,w1`
  = `0x53001C20`; `sxth x0,w1` = `0x93403C20`, `sxth w0,w1` =
  `0x13003C20`; `uxth w0,w1` = `0x53003C20`; `and x` = `0x8A020020`,
  `and w` = `0x0A020020`; `orr x` = `0xAA020020`, `orr w` =
  `0x2A020020`; `eor x` = `0xCA020020`, `eor w` = `0x4A020020`;
  `scvtf d0,x1` = `0x9E620020`, `s0,w1` = `0x1E220020`, `d0,w1` =
  `0x1E620020`, `s0,x1` = `0x9E220020`; `ucvtf d0,x1` = `0x9E630020`,
  `s0,w1` = `0x1E230020`; `fcvtzs x0,d1` = `0x9E780020`, `w0,s1` =
  `0x1E380020`, `w0,d1` = `0x1E780020`; `fcvtzu x0,d1` = `0x9E790020`,
  `w0,s1` = `0x1E390020`; `fcvt s0,d1` = `0x1E624020`, `d0,s1` =
  `0x1E22C020`; `fneg d0,d1` = `0x1E614020`, `s0,s1` = `0x1E214020`;
  `neg x0,x1` (`sub x0,xzr,x1`) = `0xCB0103E0`, `neg w` = `0x4B0103E0`;
  `udf #0` = `0x00000000`.
- Register-offset load/store: `ldr w0,[x1,x2,lsl #2]` = `0xB8627820`;
  `ldr x0,[x1,x2,lsl #3]` = `0xF8627820`; `str w0,[x1,x2,lsl #2]` =
  `0xB8227820`; `ldr w0,[x1,w2,uxtw #2]` = `0xB8625820`; `ldr x0,[x1,w2,uxtw #3]`
  = `0xF8625820`; `str w0,[x1,w2,uxtw #2]` = `0xB8225820`; `ldrsw
  x0,[x1,w2,uxtw #2]` = `0xB8A25820`; `ldrsh` = `0x78A25820`; `ldrsb` =
  `0x38A25820`; `ldr s0` = `0xBC625820`; `ldr d0` = `0xFC625820`; `str
  s0` = `0xBC225820`; `str d0` = `0xFC225820`; `ldrh w` = `0x78625820`;
  `ldrb w` = `0x38625820`.
- `add x0,x1,x2,lsl #2` = `0x8B020820`; `lsl #3` = `0x8B020C20`.
- SP moves (D-BE-7): `mov x29, sp` (`add x29, sp, #0`) = `0x910003FD`;
  `mov sp, x29` (`add sp, x29, #0`) = `0x910003BF`; `mov w0, wsp` =
  `0x110003E0`; `mov wsp, w1` = `0x1100003F`.
- `uxtw x0,w1` assembles to `mov w0,w1` (`0x2A0103E0`) — so `uxtw` is
  just a 32-bit `mov_reg`; `uxtb`/`uxth` x-forms emit the 32-bit UBFM
  word since the field is inside the low 32 bits and a w-write
  zero-extends. `sxtw w0,w1` is rejected by the assembler (no w-dest
  form; use `mov_reg`).
