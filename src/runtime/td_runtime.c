// TieDirect stage-1 runtime skeleton (C). See td_runtime.h.
#include "td_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __ANDROID__
#include <android/log.h>
#endif

static _Thread_local int32_t g_last_jni_error = 0;

void* td_alloc(int64_t size) {
  if (size <= 0) size = 1;
  return malloc((size_t)size);
}

void td_print(const TdString* text) {
  const char* data = "";
  int64_t len = 0;
  if (text != NULL && text->data != NULL) {
    data = text->data;
    len = text->len;
    if (len < 0) len = 0;
  }
#ifdef __ANDROID__
  __android_log_print(ANDROID_LOG_INFO, "TieDirect", "%.*s", (int)len, data);
#else
  if (len > 0) fwrite(data, 1, (size_t)len, stdout);
  fputc('\n', stdout);
  fflush(stdout);
#endif
}

int64_t td_strlen(const char* s) {
  if (s == NULL) return 0;
  return (int64_t)strlen(s);
}

int td_strcmp(const char* a, const char* b) {
  if (a == NULL && b == NULL) return 0;
  if (a == NULL) return -1;
  if (b == NULL) return 1;
  return strcmp(a, b);
}

// Backend-emitted string table (weak: a module without strings does
// not define it, and the references below resolve to NULL).
__attribute__((weak)) extern const TdStringEntry __td_string_table[];
__attribute__((weak)) extern const int64_t __td_string_table_count;

TdString* td_string_from_utf8(int32_t table_id) {
  if (table_id < 0 || __td_string_table == NULL) return NULL;
  if (&__td_string_table_count != NULL &&
      table_id >= __td_string_table_count) {
    return NULL;
  }
  const TdStringEntry* entry = &__td_string_table[table_id];
  TdString* obj = (TdString*)td_alloc((int64_t)sizeof(TdString));
  if (obj == NULL) td_panic_alloc(0, 0);
  obj->vtable = NULL;  // stage 1: no virtual dispatch on strings yet
  obj->len = entry->len;
  obj->data = entry->data;  // literal: point at .rodata.str, do not copy
  return obj;
}

TdString* td_string_concat(const TdString* a, const TdString* b) {
  const int64_t len_a = (a == NULL) ? 0 : a->len;
  const int64_t len_b = (b == NULL) ? 0 : b->len;
  char* data = (char*)td_alloc(len_a + len_b + 1);
  if (data == NULL) td_panic_alloc(0, 0);
  if (len_a > 0) memcpy(data, a->data, (size_t)len_a);
  if (len_b > 0) memcpy(data + len_a, b->data, (size_t)len_b);
  data[len_a + len_b] = '\0';
  TdString* obj = (TdString*)td_alloc((int64_t)sizeof(TdString));
  if (obj == NULL) {
    free(data);
    td_panic_alloc(0, 0);
  }
  obj->vtable = NULL;
  obj->len = len_a + len_b;
  obj->data = data;
  return obj;
}

TdArray* td_array_new(int64_t elem_size, int64_t len) {
  if (elem_size <= 0 || len < 0) return NULL;
  if (len > 0 && elem_size > (INT64_MAX - 16) / len) return NULL;
  const int64_t total = 16 + elem_size * len;
  TdArray* obj = (TdArray*)td_alloc(total);
  if (obj == NULL) return NULL;
  obj->vtable = NULL;  // stage 1: no array class yet
  obj->len = len;
  if (len > 0) memset(obj->elems, 0, (size_t)(elem_size * len));
  return obj;
}

void td_event_register(void* handle, const TdString* class_name,
                       int32_t event_no, void* fn_ptr) {
  // Stage-1 stub: real event dispatch lands with the event model in
  // stage 2. Accept the call so IR that registers events links.
  (void)handle;
  (void)class_name;
  (void)event_no;
  (void)fn_ptr;
}

int64_t td_event_fire(void* handle, int32_t event_no, void* args) {
  // Stage-1 stub (see td_event_register).
  (void)handle;
  (void)event_no;
  (void)args;
  return 0;
}

static void td_panic(const char* kind, int32_t file_id, int32_t line) {
#ifdef __ANDROID__
  __android_log_print(ANDROID_LOG_FATAL, "TieDirect",
                      "panic: %s at file %d:%d", kind, (int)file_id,
                      (int)line);
#else
  fprintf(stderr, "TieDirect panic: %s at file %d:%d\n", kind,
          (int)file_id, (int)line);
  fflush(stderr);
#endif
  abort();
}

void td_panic_null(int32_t file_id, int32_t line) {
  td_panic("null dereference", file_id, line);
}

void td_panic_bounds(int32_t file_id, int32_t line) {
  td_panic("index out of bounds", file_id, line);
}

void td_panic_cast(int32_t file_id, int32_t line) {
  td_panic("bad cast", file_id, line);
}

void td_panic_div_zero(int32_t file_id, int32_t line) {
  td_panic("division by zero", file_id, line);
}

void td_panic_alloc(int32_t file_id, int32_t line) {
  td_panic("allocation failed", file_id, line);
}

int32_t td_last_jni_error(void) { return g_last_jni_error; }

void td_set_last_jni_error(int32_t code) { g_last_jni_error = code; }
