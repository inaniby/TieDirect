// TieDirect stage-1 runtime skeleton (C).
//
// This is the native runtime the AArch64 backend calls into. It is
// deliberately small: heap allocation, console/log output, minimal
// string helpers, string/array objects, panic traps, event stubs and
// the JNI error slot. The backend only calls the symbols listed in
// STAGE1-DESIGN.md §4.7 (td_alloc / td_string_from_utf8 /
// td_string_concat / td_array_new / td_panic_* / td_event_register /
// td_event_fire / td_last_jni_error) plus the td_print builtin (§3.8,
// 文本.输出).
//
// Build: compiled for the target with the NDK / cross compiler, e.g.
//   aarch64-linux-gnu-gcc -c -O2 -fPIC td_runtime.c
// and linked into the app .so. On Android (__ANDROID__) td_print goes
// to logcat via __android_log_print; on the host it writes to stdout
// (so the greeting program's console form can check stdout).
//
// Threading: the JNI error slot is thread-local. td_alloc is the malloc
// wrapper; on failure it returns NULL (task contract -- unlike design
// §4.7's never-null form; callers must not dereference a NULL result
// without a check).
#ifndef TIEDIRECT_TD_RUNTIME_H
#define TIEDIRECT_TD_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Heap allocation (malloc wrapper). Returns NULL on failure.
void* td_alloc(int64_t size);

// String object layout (STAGE1-DESIGN.md §4.4):
//   offset 0: vtable pointer (NULL in stage 1 -- no virtual dispatch
//             on strings yet; the class system wires it in later);
//   offset 8: len, UTF-8 byte count (not counting the NUL);
//   offset 16: data pointer (UTF-8 bytes; literals point at .rodata.str
//              without copying).
typedef struct TdString {
  void* vtable;
  int64_t len;
  const char* data;
} TdString;

// Array object layout (STAGE1-DESIGN.md §4.4):
//   offset 0: vtable pointer (NULL in stage 1);
//   offset 8: len, element count;
//   offset 16: elements inline (flexible array, zero-initialized).
typedef struct TdArray {
  void* vtable;
  int64_t len;
  char elems[];
} TdArray;

// One entry of the backend-emitted string table (__td_string_table):
// the literal's bytes in .rodata.str and their length. The backend
// emits the table (and __td_string_table_count) into
// .data.rel.ro.tdstrtab (D-INT-24: pointers need SHF_WRITE, else
// TEXTREL); the runtime declares both weak, so a module without
// strings links.
typedef struct TdStringEntry {
  const char* data;
  int64_t len;
} TdStringEntry;

// Print a text object (its UTF-8 bytes + a newline; logcat on Android,
// stdout on host). NULL prints an empty line. The IR builtin 文本.输出
// passes the text object itself, not a C string.
void td_print(const TdString* text);

// Minimal string helpers (NULL-tolerant).
int64_t td_strlen(const char* s);
int td_strcmp(const char* a, const char* b);

// Build a string object from the module string table entry `table_id`
// (§4.7: td_string_from_utf8(table_id: i32): text). The data pointer
// refers to the literal in .rodata.str (no copy). Returns NULL for an
// out-of-range id or when no string table was linked; panics on
// allocation failure.
TdString* td_string_from_utf8(int32_t table_id);

// Concatenate two strings into a fresh object (bytes are copied).
// Either argument may be NULL (treated as empty).
TdString* td_string_concat(const TdString* a, const TdString* b);

// Allocate an array object (§4.7: td_array_new(elem_size: i64, len:
// i64): ptr). Elements are zero-initialized. Returns NULL on a bad
// size/length or allocation failure.
TdArray* td_array_new(int64_t elem_size, int64_t len);

// Event registration / firing (§4.7, §3.8 #2). Stage-1 stubs: they
// accept the call and return 0; real dispatch lands with the event
// model in stage 2.
void td_event_register(void* handle, const TdString* class_name,
                       int32_t event_no, void* fn_ptr);
int64_t td_event_fire(void* handle, int32_t event_no, void* args);

// Panic traps (never return). The backend passes the call site's
// (file_id, line) as hidden arguments (design C-N42); the runtime logs
// "file <id>:<line>" because it does not know the file paths.
void td_panic_null(int32_t file_id, int32_t line);
void td_panic_bounds(int32_t file_id, int32_t line);
void td_panic_cast(int32_t file_id, int32_t line);
void td_panic_div_zero(int32_t file_id, int32_t line);
void td_panic_alloc(int32_t file_id, int32_t line);

// Thread-local last-JNI-error slot (design §4.5: a JNI call that raised
// a Java exception clears it and stores a generic code here; 0 = none).
int32_t td_last_jni_error(void);
void td_set_last_jni_error(int32_t code);

#ifdef __cplusplus
}
#endif

#endif  // TIEDIRECT_TD_RUNTIME_H
