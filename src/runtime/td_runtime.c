// TieDirect stage-2 runtime (C). See td_runtime.h.
//
// Stage-2 additions (STAGE2-DESIGN.md): real event dispatch
// (td_event_register / td_event_fire), the input pump (D-INT-26),
// JNI_OnLoad + td_jni_init_cache (D-BE-12), the pending-callback
// tables and the Java->native forwarder helpers (td_on_*).
//
// JNI without jni.h: the runtime never includes <jni.h> (the host
// build has no Android sysroot). JNIEnv*/JavaVM* are opaque void* and
// their functions are reached through the function tables at the
// offsets verified against the JDK's jni.h (FindClass 48,
// GetMethodID 264, GetStaticMethodID 904, CallStaticObjectMethod 912,
// NewGlobalRef 168,
// ExceptionOccurred 120, ExceptionClear 136, NewObject 224,
// NewObjectA 240, CallObjectMethodA 288, CallBooleanMethodA 312,
// CallIntMethod 392, CallVoidMethod 488, CallVoidMethodA 504,
// NewObjectArray 1376, SetObjectArrayElement 1392;
// JavaVM: the table is JNIInvokeInterface (GetEnv slot 6 = byte 48,
// AttachCurrentThread slot 4 = byte 32, DetachCurrentThread slot 5),
// reached by ONE dereference of the JavaVM* first — JavaVM* is a
// pointer to the table pointer (NDK jni.h: typedef const struct
// JNIInvokeInterface* JavaVM), so the call is (*vm)->GetEnv(vm, ...).
// Indexing the table straight off the JavaVM* reads garbage past the
// JavaVM object (D-INT-43). JNIEnv: the SAME rule (D-INT-44) — a
// JNIEnv* value is a pointer to the table pointer, not the table (in
// ART it is the address of the thread's JNIEnvExt object, whose first
// field is the JNINativeInterface*; NDK jni.h: struct _JNIEnv has
// `functions` first; the C call is (*env)->FindClass(env, ...)).
// Indexing the table straight off env reads JNIEnvExt+idx*8 — on
// device, JNIEnvExt+48 held a heap pointer, and the first FindClass
// call in td_jni_init_cache jumped into non-executable scudo heap
// (SIGSEGV, 11th device log; tombstone fault at
// td_jni_init_cache+108, the first FindClass blr). The fake-JNI
// runtime tests assert the same offsets, with the fake JavaVM*
// modelled as a pointer to the table pointer and the fake JNIEnv*
// modelled as a fake JNIEnvExt object whose first field is the table,
// exactly like the real ABI.
#include "td_runtime.h"
#include "td_jni_cache.h"
#include "td_dbg_font.h"
// S4-DBG-5：链接器只编一个运行时 C 文件（src/packaging/linker.cpp
// 的 runtime_c_path），故把手绘字体表并入同一 TU（链接器不动；
// td_dbg_font.c 自含其头文件包含）。
#include "td_dbg_font.c"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#ifdef __ANDROID__
#include <android/log.h>
#include <android/input.h>
#include <android/looper.h>
#include <android/native_activity.h>
#include <android/native_window.h>
// S4-DBG：ANativeWindow_fromSurface 不在 native_window.h，在
// native_window_jni.h（NDK 头自带强符号；host 分支见下弱声明）。
#include <android/native_window_jni.h>
#else
// Host build: minimal ABI-compatible stand-ins (field order copied
// from the NDK headers; only the fields the runtime touches are
// listed). The libandroid functions are declared weak: a host binary
// without stubs links (they resolve to NULL) and the pump no-ops;
// the runtime tests provide strong stub definitions.
typedef struct ALooper ALooper;
typedef struct AInputQueue AInputQueue;
typedef struct AInputEvent AInputEvent;
typedef struct ANativeActivityCallbacks {
  void (*onStart)(void* activity);
  void (*onResume)(void* activity);
  void* (*onSaveInstanceState)(void* activity, size_t* outSize);
  void (*onPause)(void* activity);
  void (*onStop)(void* activity);
  void (*onDestroy)(void* activity);
  void (*onWindowFocusChanged)(void* activity, int hasFocus);
  void (*onNativeWindowCreated)(void* activity, void* window);
  void (*onNativeWindowResized)(void* activity, void* window);
  void (*onNativeWindowRedrawNeeded)(void* activity, void* window);
  void (*onNativeWindowDestroyed)(void* activity, void* window);
  void (*onInputQueueCreated)(void* activity, void* queue);
  void (*onInputQueueDestroyed)(void* activity, void* queue);
  void (*onContentRectChanged)(void* activity, const void* rect);
  void (*onConfigurationChanged)(void* activity);
  void (*onLowMemory)(void* activity);
} ANativeActivityCallbacks;
typedef struct ANativeActivity {
  ANativeActivityCallbacks* callbacks;
  void* vm;
  void* env;
  void* clazz;
  const char* internalDataPath;
  const char* externalDataPath;
  int32_t sdkVersion;
  void* instance;
  void* assetManager;
  const char* obbPath;
} ANativeActivity;
__attribute__((weak)) ALooper* ALooper_forThread(void);
__attribute__((weak)) ALooper* ALooper_prepare(int opts);
// 第 4 阶段 C6：UI 恢复投递（S4-C15 (a)）挂 eventfd 用的 ALooper_addFd /
// ALooper_removeFd（宿主弱声明；Android 上走 <android/looper.h> 的强符号）。
__attribute__((weak)) int ALooper_addFd(ALooper* looper, int fd, int ident,
                                        int events,
                                        int (*callback)(int fd, int events,
                                                        void* data),
                                        void* data);
__attribute__((weak)) int ALooper_removeFd(ALooper* looper, int fd);
__attribute__((weak)) void AInputQueue_attachLooper(
    AInputQueue* queue, ALooper* looper, int ident,
    int (*callback)(int fd, int events, void* data), void* data);
__attribute__((weak)) void AInputQueue_detachLooper(AInputQueue* queue);
__attribute__((weak)) int32_t AInputQueue_getEvent(AInputQueue* queue,
                                                   AInputEvent** outEvent);
__attribute__((weak)) int32_t
AInputQueue_preDispatchEvent(AInputQueue* queue, AInputEvent* event);
__attribute__((weak)) void AInputQueue_finishEvent(AInputQueue* queue,
                                                   AInputEvent* event,
                                                   int handled);
__attribute__((weak)) int32_t AInputEvent_getType(const AInputEvent* event);
__attribute__((weak)) int32_t AKeyEvent_getAction(const AInputEvent* event);
__attribute__((weak)) int32_t AKeyEvent_getKeyCode(const AInputEvent* event);
// 第 3 段 W6：触摸事件走 NDK 的 AMotionEvent_*（AInputEvent 直读，
// 无须 JNI；Java 侧的 MotionEvent 对象才走 JNI 缓存槽 8）。
__attribute__((weak)) int32_t AMotionEvent_getAction(const AInputEvent* event);
__attribute__((weak)) float AMotionEvent_getX(const AInputEvent* event,
                                              size_t pointer_index);
__attribute__((weak)) float AMotionEvent_getY(const AInputEvent* event,
                                              size_t pointer_index);
__attribute__((weak)) void ANativeActivity_finish(ANativeActivity* activity);
// D-INT-69: native window (ANativeWindow_*). Same weak pattern as the
// input-queue functions: the host build has no libandroid, the
// runtime tests provide strong stubs. Struct layouts copied from
// the NDK headers (native_window.h, rect.h).
typedef struct ANativeWindow ANativeWindow;
typedef struct ARect {
  int32_t left;
  int32_t top;
  int32_t right;
  int32_t bottom;
} ARect;
typedef struct ANativeWindow_Buffer {
  int32_t width;
  int32_t height;
  int32_t stride;
  int32_t format;
  void* bits;
  uint32_t reserved[6];
} ANativeWindow_Buffer;
__attribute__((weak)) int32_t ANativeWindow_getWidth(ANativeWindow* window);
__attribute__((weak)) int32_t ANativeWindow_getHeight(ANativeWindow* window);
__attribute__((weak)) int32_t ANativeWindow_getFormat(ANativeWindow* window);
// D-INT-78: set the window buffer format to RGBA_8888 on creation
// (same weak pattern; the NDK link resolves it against -landroid).
__attribute__((weak)) int32_t ANativeWindow_setBuffersGeometry(
    ANativeWindow* window, int32_t width, int32_t height, int32_t format);
__attribute__((weak)) int32_t ANativeWindow_lock(ANativeWindow* window,
    ANativeWindow_Buffer* outBuffer, ARect* inOutDirtyBounds);
__attribute__((weak)) void ANativeWindow_unlockAndPost(ANativeWindow* window);
// S4-DBG：Surface → ANativeWindow 的转换与释放（宿主弱声明；
// Android 上走 <android/native_window.h> 的强符号）。host 构建无
// libandroid 时为 NULL，badge 通路 fail-open（见
// td_on_debug_surface_created）。
__attribute__((weak)) ANativeWindow* ANativeWindow_fromSurface(
    void* env, void* surface);
__attribute__((weak)) void ANativeWindow_release(ANativeWindow* window);
#endif
// JNIEnv* function-table slot indices (jni.h order; see file header).
enum {
  TD_JNI_IDX_FIND_CLASS = 6,
  TD_JNI_IDX_EXCEPTION_OCCURRED = 15,
  TD_JNI_IDX_EXCEPTION_DESCRIBE = 16,
  TD_JNI_IDX_EXCEPTION_CLEAR = 17,
  TD_JNI_IDX_NEW_GLOBAL_REF = 21,
  TD_JNI_IDX_DELETE_GLOBAL_REF = 22, /* jni.h: NewGlobalRef 21,
      DeleteGlobalRef 22, DeleteLocalRef 23 (D-INT-47: the destroy
      hook releases the receiver's global ref) */
  TD_JNI_IDX_DELETE_LOCAL_REF = 23,
  TD_JNI_IDX_NEW_OBJECT = 28,
  TD_JNI_IDX_GET_OBJECT_CLASS = 31,
  TD_JNI_IDX_GET_METHOD_ID = 33,
  TD_JNI_IDX_GET_STATIC_METHOD_ID = 113, /* jni.h: GetFieldID 94,
      SetLongField 110, GetStaticMethodID 113 (904/8; see file header) */
  // D-75 H1: CallStaticObjectMethod 114 (912/8) — Looper.getMainLooper().
  // Verified against the host JDK jni.h (struct JNINativeInterface_:
  // GetStaticMethodID 113, then the CallStatic* family in type order,
  // Object first) and cross-checked by the backend's
  // CallStaticIntMethodA == 1048 (131*8).
  TD_JNI_IDX_CALL_STATIC_OBJECT_METHOD = 114,
  // 第 4 阶段 B1-1：静态字段读（通知的 SDK 判定与小图标解析用）。
  // 槽位按 NDK sysroot jni.h 的 JNINativeInterface_ 顺序核对：
  // CallStaticVoidMethod 141（每型 3 槽：Method/MethodV/MethodA），
  // 其后 GetStaticFieldID 144、GetStaticObjectField 145、
  // GetStaticBooleanField 146、GetStaticByteField 147、
  // GetStaticCharField 148、GetStaticShortField 149、
  // GetStaticIntField 150（与本文件既有的 GetFieldID 94 /
  // GetIntField 100 同款按型排布；另见 tests/runtime 的 fake 槽位）。
  TD_JNI_IDX_GET_STATIC_FIELD_ID = 144,
  TD_JNI_IDX_GET_STATIC_INT_FIELD = 150,
  TD_JNI_IDX_CALL_OBJECT_METHOD = 34,
  TD_JNI_IDX_CALL_BOOLEAN_METHOD = 37,
  TD_JNI_IDX_CALL_INT_METHOD = 49,
  // 第 3 段 W6：CallFloatMethod 55（jni.h 的调用族按类型排，每型 3 槽：
  // Object 34、Boolean 37、Byte 40、Char 43、Short 46、Int 49、Long
  // 52、Float 55、Double 58、Void 61；悬浮窗触摸读 MotionEvent.getX/
  // getY 时用）。
  TD_JNI_IDX_CALL_FLOAT_METHOD = 55,
  TD_JNI_IDX_CALL_VOID_METHOD = 61,
  TD_JNI_IDX_GET_FIELD_ID = 94,
  // D-INT-66: JNI Get/Set*Field (jni.h order, verified against the
  // NDK sysroot jni.h: GetFieldID 94, Get*Field 95-103, Set*Field
  // 104-112). The carrier is the canonical store for Activity
  // fields; native code reads/writes them through these slots
  // (td_activity_field_get/set), so the native object's stale copy
  // is never consulted.
  TD_JNI_IDX_GET_OBJECT_FIELD = 95,
  TD_JNI_IDX_GET_BOOLEAN_FIELD = 96,
  TD_JNI_IDX_GET_BYTE_FIELD = 97,
  TD_JNI_IDX_GET_CHAR_FIELD = 98,
  TD_JNI_IDX_GET_SHORT_FIELD = 99,
  TD_JNI_IDX_GET_INT_FIELD = 100,
  TD_JNI_IDX_GET_LONG_FIELD = 101,
  TD_JNI_IDX_GET_FLOAT_FIELD = 102,
  TD_JNI_IDX_GET_DOUBLE_FIELD = 103,
  TD_JNI_IDX_SET_OBJECT_FIELD = 104,
  TD_JNI_IDX_SET_BOOLEAN_FIELD = 105,
  TD_JNI_IDX_SET_BYTE_FIELD = 106,
  TD_JNI_IDX_SET_CHAR_FIELD = 107,
  TD_JNI_IDX_SET_SHORT_FIELD = 108,
  TD_JNI_IDX_SET_INT_FIELD = 109,
  TD_JNI_IDX_SET_LONG_FIELD = 110,
  TD_JNI_IDX_SET_FLOAT_FIELD = 111,
  TD_JNI_IDX_SET_DOUBLE_FIELD = 112,
  TD_JNI_IDX_NEW_STRING_UTF = 167,
  TD_JNI_IDX_GET_STRING_UTF_LENGTH = 168,
  TD_JNI_IDX_GET_STRING_UTF_CHARS = 169,
  TD_JNI_IDX_RELEASE_STRING_UTF_CHARS = 170,
  TD_JNI_IDX_GET_ARRAY_LENGTH = 171,
  TD_JNI_IDX_NEW_OBJECT_ARRAY = 172,
  TD_JNI_IDX_GET_OBJECT_ARRAY_ELEMENT = 173,
  TD_JNI_IDX_SET_OBJECT_ARRAY_ELEMENT = 174,
  // D-INT-115：NewIntArray 179（jni.h 顺序：NewBooleanArray 175、
  // NewByteArray 176、NewCharArray 177、NewShortArray 178、NewIntArray
  // 179；dispatch 探针读 View.getLocationOnScreen(int[2]) 用）。
  TD_JNI_IDX_NEW_INT_ARRAY = 179,
  TD_JNI_IDX_GET_INT_ARRAY_ELEMENTS = 187,
  TD_JNI_IDX_RELEASE_INT_ARRAY_ELEMENTS = 195,
  TD_JNI_IDX_REGISTER_NATIVES = 215, /* jni.h: SetDoubleArrayRegion 214,
                                        RegisterNatives 215,
                                        UnregisterNatives 216 */
};
// JavaVM* function-table slot indices (JNIInvokeInterface, NDK
// jni.h: reserved0..2, DestroyJavaVM 3, AttachCurrentThread 4,
// DetachCurrentThread 5, GetEnv 6, AttachCurrentThreadAsDaemon 7).
// These are indices WITHIN the interface struct: a JavaVM* is a
// pointer TO the struct (typedef const struct JNIInvokeInterface*
// JavaVM), so the call is (*vm)->GetEnv(vm, ...) — one dereference
// first. D-INT-43: the old td_jni_env indexed the table straight off
// the JavaVM* (missing that dereference) and read garbage 32/48
// bytes past the JavaVM object, so GetEnv and AttachCurrentThread
// both "failed" on device even though the main thread is attached
// (10th device log: TID == PID, yet "no JNIEnv" on every path).
enum {
  TD_JVM_IDX_ATTACH_CURRENT_THREAD = 4,
  TD_JVM_IDX_DETACH_CURRENT_THREAD = 5,
  TD_JVM_IDX_GET_ENV = 6,
};

#define TD_JNI_VERSION_1_6 0x00010006
#define TD_JNI_OK 0
#define TD_JNI_EDETACHED (-2)
#define TD_JNI_EVERSION (-3)
#define TD_JNI_ABORT 2

static _Thread_local int32_t g_last_jni_error = 0;

// JavaVM* saved by JNI_OnLoad or taken from ANativeActivity->vm in
// td_input_init (D-INT-41: NativeActivity loads the .so with
// android_dlopen_ext, never via System.loadLibrary, so the VM never
// calls JNI_OnLoad); the JNIEnv* cache is thread-local (design §4.5:
// a global JNIEnv* would be wrong under threads).
static void* g_td_java_vm = NULL;
static _Thread_local void* g_td_env = NULL;

// Test-log mirror（第 2 件）：TieDirect 的日志输出（td_log + td_print，
// logcat 上是同一路）同时写一份到应用私有目录 test-log.txt，
// 用户直接 pull 文件看测试结果，adb 只抓崩溃日志。
// 形态：每次启动清空重写（fopen "w"）；每行带 wall clock 时间戳
// HH:MM:SS.mmm（本地时，与 logcat 对得上）+ 级别 I/W；写完立即
// fflush（行缓冲，不等进程退出）；拿不到 filesDir 或写失败时静
// 默只走 logcat，永不崩。多线程写同一文件用一把静态锁串行（运行
// 时已有 g_td_tts_lock 同款先例）；镜像写永不调 td_log（无递归）。
// 进程内只认一个文件：init 时先关旧的再以 "w" 重开。
static FILE* g_td_log_file = NULL;
static pthread_mutex_t g_td_log_file_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_td_log_file_dead = 0;  // 写失败过一次：停写，不再重试

static void td_log_file_write(const char* level, const char* data,
                              int64_t len) {
  if (data == NULL || len <= 0) return;
  pthread_mutex_lock(&g_td_log_file_lock);
  if (g_td_log_file == NULL || g_td_log_file_dead) {
    pthread_mutex_unlock(&g_td_log_file_lock);
    return;
  }
  struct timespec ts;
  struct tm tmv;
  char tbuf[32];
  if (clock_gettime(CLOCK_REALTIME, &ts) == 0 &&
      localtime_r(&ts.tv_sec, &tmv) != NULL) {
    snprintf(tbuf, sizeof(tbuf), "%02d:%02d:%02d.%03d", tmv.tm_hour,
             tmv.tm_min, tmv.tm_sec, (int)(ts.tv_nsec / 1000000));
  } else {
    snprintf(tbuf, sizeof(tbuf), "??:??:??.???");
  }
  if (fprintf(g_td_log_file, "%s %s %.*s\n", tbuf, level, (int)len,
              data) < 0 ||
      fflush(g_td_log_file) != 0) {
    g_td_log_file_dead = 1;
    fclose(g_td_log_file);
    g_td_log_file = NULL;
  }
  pthread_mutex_unlock(&g_td_log_file_lock);
}

// Open <dir>/test-log.txt for writing (truncate). Any failure is
// silent: the file stays closed and logging continues to logcat only.
static void td_log_file_open(const char* dir) {
  if (dir == NULL || dir[0] == '\0') return;
  size_t n = strlen(dir);
  char path[1024];
  if (n + 14 >= sizeof(path)) return;  // "/test-log.txt" 13 字符 + NUL
  memcpy(path, dir, n);
  memcpy(path + n, "/test-log.txt", 14);
  pthread_mutex_lock(&g_td_log_file_lock);
  if (g_td_log_file != NULL) fclose(g_td_log_file);
  g_td_log_file = fopen(path, "w");
  g_td_log_file_dead = 0;
  pthread_mutex_unlock(&g_td_log_file_lock);
}

// Test-only: open the test-log mirror in an explicit directory (host
// tests have no Context/filesDir). Same truncate semantics.
void td_test_log_init_with_dir(const char* dir) { td_log_file_open(dir); }

// Test-only: close the mirror (test isolation; the mirror flushes
// every line, so closing is only about a clean next open).
void td_test_log_close(void) {
  pthread_mutex_lock(&g_td_log_file_lock);
  if (g_td_log_file != NULL) {
    fclose(g_td_log_file);
    g_td_log_file = NULL;
  }
  g_td_log_file_dead = 0;
  pthread_mutex_unlock(&g_td_log_file_lock);
}

// One log line (logcat on Android, stderr on host).
static void td_log(int is_warn, const char* fmt, ...) {
  char buf[512];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
#ifdef __ANDROID__
  __android_log_print(is_warn ? ANDROID_LOG_WARN : ANDROID_LOG_INFO,
                      "TieDirect", "%s", buf);
#else
  fprintf(stderr, "TieDirect %s: %s\n", is_warn ? "warn" : "info", buf);
  fflush(stderr);
#endif
  td_log_file_write(is_warn ? "W" : "I", buf, (int64_t)strlen(buf));
}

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
  td_log_file_write("I", data, len);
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

// D-INT-103: == on 文本 compares contents, not TdString pointers.
// NULL is treated as the empty string (same convention as
// td_string_concat and td_task_error_message's NULL -> "" rule).
int32_t td_string_eq(const TdString* a, const TdString* b) {
  const int64_t len_a =
      (a == NULL || a->data == NULL) ? 0 : a->len;
  const int64_t len_b =
      (b == NULL || b->data == NULL) ? 0 : b->len;
  if (len_a != len_b) return 0;
  if (len_a <= 0) return 1;
  return memcmp(a->data, b->data, (size_t)len_a) == 0 ? 1 : 0;
}

TdString* td_string_from_cstr(const char* s, int64_t len) {
  if (s == NULL) len = 0;
  if (len < 0) len = (int64_t)strlen(s);
  char* data = (char*)td_alloc(len + 1);
  if (data == NULL) td_panic_alloc(0, 0);
  if (len > 0) memcpy(data, s, (size_t)len);
  data[len] = '\0';
  TdString* obj = (TdString*)td_alloc((int64_t)sizeof(TdString));
  if (obj == NULL) {
    free(data);
    td_panic_alloc(0, 0);
  }
  obj->vtable = NULL;
  obj->len = len;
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

// Event dispatch (stage 2, S2-N26/S2-N27). The registry is a fixed
// 256-entry table: (handle, class_name, event_no) -> fn_ptr.
// Registration upserts by the full key; firing looks up by
// (handle, event_no) and calls the most recently registered match.
//
// Known limit (design gap, see stage2/w3-w4-NOTES.md): event numbers
// are class-local (sema numbers each class's events from 1), so two
// event blocks on the same instance can share (handle, event_no) when
// one targets a base-class event and the other a derived-class event
// with the same number. td_event_fire cannot tell them apart (it is
// not passed a class name); last registration wins. The compiler
// would have to pass a class name to td_event_fire, or number events
// per hierarchy, to close this.
#define TD_EVENT_REGISTRY_MAX 256
#define TD_EVENT_MAX_ARGS 7  // handler takes (handle, arg0..arg6) in x0..x7

typedef struct {
  void* handle;
  char* class_name;  // owned copy (bytes, NUL-terminated)
  int64_t class_len;
  int32_t event_no;
  void* fn_ptr;
  uint32_t seq;  // registration order (last wins on lookup)
} TdEventEntry;

static TdEventEntry g_td_events[TD_EVENT_REGISTRY_MAX];
static uint32_t g_td_event_count = 0;
static uint32_t g_td_event_seq = 0;

static int td_event_name_eq(const TdEventEntry* e, const char* name,
                            int64_t len) {
  if (e->class_len != len) return 0;
  if (len == 0) return 1;
  return memcmp(e->class_name, name, (size_t)len) == 0;
}

static void td_panic(const char* kind, int32_t file_id, int32_t line);

void td_event_register(void* handle, const TdString* class_name,
                       int32_t event_no, void* fn_ptr) {
  if (handle == NULL || fn_ptr == NULL) {
    td_log(1, "td_event_register: null handle or handler, ignored");
    return;
  }
  const char* name = "";
  int64_t name_len = 0;
  if (class_name != NULL && class_name->data != NULL && class_name->len > 0) {
    name = class_name->data;
    name_len = class_name->len;
  }
  for (uint32_t i = 0; i < g_td_event_count; ++i) {
    if (g_td_events[i].handle == handle &&
        g_td_events[i].event_no == event_no &&
        td_event_name_eq(&g_td_events[i], name, name_len)) {
      g_td_events[i].fn_ptr = fn_ptr;
      g_td_events[i].seq = ++g_td_event_seq;
      return;
    }
  }
  if (g_td_event_count >= TD_EVENT_REGISTRY_MAX) {
    // A full registry is a compiler bug (design §1.2.2), not a
    // runtime error: explode at startup rather than dropping events.
    td_panic("event registry full", 0, 0);
  }
  char* copy = (char*)td_alloc(name_len + 1);
  if (copy == NULL) td_panic_alloc(0, 0);
  if (name_len > 0) memcpy(copy, name, (size_t)name_len);
  copy[name_len] = '\0';
  TdEventEntry* e = &g_td_events[g_td_event_count++];
  e->handle = handle;
  e->class_name = copy;
  e->class_len = name_len;
  e->event_no = event_no;
  e->fn_ptr = fn_ptr;
  e->seq = ++g_td_event_seq;
}

int64_t td_event_fire(void* handle, int32_t event_no, void* args) {
  if (handle == NULL) return 0;
  const TdEventEntry* best = NULL;
  for (uint32_t i = 0; i < g_td_event_count; ++i) {
    if (g_td_events[i].handle == handle &&
        g_td_events[i].event_no == event_no) {
      if (best == NULL || g_td_events[i].seq > best->seq) {
        best = &g_td_events[i];
      }
    }
  }
  // 第 4 阶段 E4：桥挂接（设计稿 §5.4；决策 S4-E3 (a)、S4-E6 (a)）。
  // 顺序写死：事件块先跑 → 桥完成 → 有完成且 UI 线程时条件排空 →
  // 返回事件块的返回值原样。挂接点在 best == NULL 的提前返回之外：
  // 无订阅时桥照常工作（ret 仍为 0）；无订阅 + 无等待者时行为不变
  // （日志照打、返回 0）。排空只在有完成时发生——无等待者的分发零
  // 变化（热路径不加锁、不加排空；R-E1）。完成分两段：先全部完成
  // （td_bridge_complete 内只入队不执行段），再由本处排空；排空绝
  // 不写进完成循环内（R-E2：排空会同步执行恢复段，恢复段里可能取
  // 消另一等待者或新订阅，边完成边排空会改等待者列表）。
  int64_t ret = 0;
  if (best == NULL) {
    // Unsubscribed events are silently dropped by design (§1.2.2):
    // warn, do not crash.
    td_log(1, "no handler for event %d (handle %p)", (int)event_no, handle);
  } else {
    // D-INT-42: log every dispatch (event 1 = 创建完毕, 2 = 申请权限完毕,
    // 4 = 获得广播 in the demo) so the next device log shows whether the
    // handler was reached at all.
    td_log(0, "event %d dispatched to %s", (int)event_no,
           best->class_name != NULL ? best->class_name : "");
    // Handlers are compiled (handle, arg0, ...) functions: unpack the
    // TdArray* args pack (the same pack TriggerEvent builds) into
    // integer registers. Integer/pointer/text/bool params arrive intact;
    // a float/double param would arrive as raw bits in an integer
    // register (its handler reads d0) — unsupported, see NOTES.
    // Return value: the handler's x0. For void handlers x0 is
    // unspecified (the backend does not zero it on void return), so
    // callers must ignore the result for void events (S2-N27's "void
    // events return 0" cannot be told apart at runtime — the registry
    // carries no return type; see NOTES).
    typedef int64_t (*TdHandlerFn)(void*, int64_t, int64_t, int64_t, int64_t,
                                   int64_t, int64_t, int64_t);
    TdHandlerFn fn = (TdHandlerFn)best->fn_ptr;
    int64_t slots[TD_EVENT_MAX_ARGS] = {0, 0, 0, 0, 0, 0, 0};
    if (args != NULL) {
      const TdArray* pack = (const TdArray*)args;
      int64_t n = pack->len;
      if (n < 0) n = 0;
      if (n > TD_EVENT_MAX_ARGS) n = TD_EVENT_MAX_ARGS;
      if (n > 0) {
        const int64_t* elems = (const int64_t*)pack->elems;
        for (int64_t i = 0; i < n; ++i) slots[i] = elems[i];
      }
    }
    ret = fn(handle, slots[0], slots[1], slots[2], slots[3], slots[4],
             slots[5], slots[6]);
  }
  int completed = td_bridge_complete(handle, event_no, args);
  if (completed > 0 && td_task_on_ui_thread())
    td_task_drain_ui_resumes();  // D-70 (ii) 同款
  return ret;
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

// D-INT-90: log a $code (CallCode) JNI call failure with the TieDirect
// tag (see td_runtime.h). The generated sequence already prints the
// ART exception text via ExceptionDescribe, but that goes to a
// non-TieDirect tag and is invisible in a TieDirect-filtered logcat.
void td_log_code_call_fail(const char* method_name, int32_t reason) {
  td_log(1, "code call %s failed: %s", method_name != NULL ? method_name : "?",
         reason == 1 ? "method lookup failed" : "call threw");
}

// ---------------------------------------------------------------------------
// JNI layer (stage 2, D-BE-12 / §4.5).
//
// The backend emits one .bss slot pair per fixed framework cache item
// (td_jni_cache.h); the runtime fills them here at JNI_OnLoad or from
// td_input_init (D-INT-41).
// Callers read them back through td_jni_cached_class/method.
// ---------------------------------------------------------------------------

// The backend defines these symbols (NOBITS .bss, 8 bytes each); the
// runtime only declares them. The runtime tests define them instead
// (they link td_runtime.c without a backend object).
#define TD_JNI_SLOT_DECL(n) \
  extern void* __td_jni_class_##n; \
  extern void* __td_jni_method_##n;
TD_JNI_SLOT_DECL(0)
TD_JNI_SLOT_DECL(1)
TD_JNI_SLOT_DECL(2)
TD_JNI_SLOT_DECL(3)
TD_JNI_SLOT_DECL(4)
TD_JNI_SLOT_DECL(5)
TD_JNI_SLOT_DECL(6)
TD_JNI_SLOT_DECL(7)
TD_JNI_SLOT_DECL(8)
TD_JNI_SLOT_DECL(9)
// D-75 H1: Handler / Looper cache slots (td_jni_cache.h 10-12).
TD_JNI_SLOT_DECL(10)
TD_JNI_SLOT_DECL(11)
TD_JNI_SLOT_DECL(12)

static void** kTdJniClassSlots[TD_JNI_CACHE_COUNT] = {
    &__td_jni_class_0, &__td_jni_class_1, &__td_jni_class_2,
    &__td_jni_class_3, &__td_jni_class_4, &__td_jni_class_5,
    &__td_jni_class_6, &__td_jni_class_7, &__td_jni_class_8,
    &__td_jni_class_9, &__td_jni_class_10, &__td_jni_class_11,
    &__td_jni_class_12};
static void** kTdJniMethodSlots[TD_JNI_CACHE_COUNT] = {
    &__td_jni_method_0, &__td_jni_method_1, &__td_jni_method_2,
    &__td_jni_method_3, &__td_jni_method_4, &__td_jni_method_5,
    &__td_jni_method_6, &__td_jni_method_7, &__td_jni_method_8,
    &__td_jni_method_9, &__td_jni_method_10, &__td_jni_method_11,
    &__td_jni_method_12};

// Fixed framework call table, indexed by TdJniCacheSlot (td_jni_cache.h).
// All entries are instance methods except IntentFilter.<init> (a
// constructor, resolved with GetMethodID("<init>") like any method)
// and the entries flagged is_static, which are resolved with
// GetStaticMethodID (D-INT-46: GetMethodID resolves instance methods
// only — on ART it returns NULL + NoSuchMethodError for a static
// method, so a static entry must never go through the instance path).
typedef struct {
  const char* class_name;
  const char* method_name;
  const char* descriptor;
  int is_static;
} TdJniCacheItem;

static const TdJniCacheItem kTdJniCacheItems[TD_JNI_CACHE_COUNT] = {
    {"android/app/Activity", "requestPermissions",
     "([Ljava/lang/String;I)V", 0},
    {"android/content/Context", "checkSelfPermission",
     "(Ljava/lang/String;)I", 0},
    {"android/app/Activity", "shouldShowRequestPermissionRationale",
     "(Ljava/lang/String;)Z", 0},
    {"android/content/Context", "registerReceiver",
     "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)"
     "Landroid/content/Intent;", 0},
    {"android/content/Intent", "getAction", "()Ljava/lang/String;", 0},
    {"android/content/Intent", "getData", "()Landroid/net/Uri;", 0},
    {"android/net/Uri", "toString", "()Ljava/lang/String;", 0},
    {"android/content/IntentFilter", "<init>", "(Ljava/lang/String;)V", 0},
    // 第 3 段 W5：MotionEvent.getAction（悬浮窗触摸；填充失败即
    // td_panic，与其余固定槽同口径，S2-N33）。
    {"android/view/MotionEvent", "getAction", "()I", 0},
    // 第 3 段 W6：Activity.startActivityForResult（启动活动并等待返回）。
    {"android/app/Activity", "startActivityForResult",
     "(Landroid/content/Intent;I)V", 0},
    // D-75 H1：UI 恢复唤醒的 Handler（主 looper）+ 主 looper 取法。
    // Handler 出现两次是刻意的：每个槽位是一对（类，方法），
    // <init> 与 post 各占一个槽位（与 Activity 出现多次同款）。
    {"android/os/Handler", "<init>", "(Landroid/os/Looper;)V", 0},
    {"android/os/Handler", "post", "(Ljava/lang/Runnable;)Z", 0},
    {"android/os/Looper", "getMainLooper", "()Landroid/os/Looper;", 1},
};

// One JNIEnv* table lookup. A JNIEnv* value is NOT the table: in
// ART it is the address of the thread's JNIEnvExt object, whose first
// field is the JNINativeInterface* (NDK jni.h: struct _JNIEnv has
// `functions` first; the C call is (*env)->FindClass(env, ...)).
// Dereference once to reach the table, then index. D-INT-44: the old
// macro indexed the table straight off env (no dereference) and read
// JNIEnvExt+48 as FindClass; on device that word is a heap pointer,
// and td_jni_init_cache+108 (the first FindClass blr) jumped into
// non-executable scudo heap (SIGSEGV, 11th device log). Returns NULL
// when env or the table is NULL; every caller NULL-checks the
// returned function pointer before calling it, so a NULL table can
// never turn into an indirect call.
static void* td_jni_table_fn(void* env, int32_t idx) {
  if (env == NULL) return NULL;
  void** table = *(void***)env;
  if (table == NULL) return NULL;
  return table[idx];
}
#define TD_JNI_FN(env, idx, type) ((type)td_jni_table_fn((env), (idx)))

static void* td_jni_find_class(void* env, const char* name) {
  typedef void* (*Fn)(void*, const char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_FIND_CLASS, Fn);
  return f == NULL ? NULL : f(env, name);
}

static void* td_jni_new_global_ref(void* env, void* obj) {
  typedef void* (*Fn)(void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_GLOBAL_REF, Fn);
  return f == NULL ? NULL : f(env, obj);
}

// D-INT-47: release a global ref (the destroy hook drops the
// receiver's, so the TieDirectReceiver instance can be collected
// once the system unregisters it).
static void td_jni_delete_global_ref(void* env, void* obj) {
  typedef void (*Fn)(void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_DELETE_GLOBAL_REF, Fn);
  if (f != NULL) f(env, obj);
}

static void* td_jni_get_method_id(void* env, void* clazz, const char* name,
                                  const char* sig) {
  typedef void* (*Fn)(void*, void*, const char*, const char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_METHOD_ID, Fn);
  return f == NULL ? NULL : f(env, clazz, name, sig);
}

// D-INT-46: GetStaticMethodID (slot 113) resolves static methods only.
// The carrier native methods are static (DEX access_flags 0x109:
// public|static|native), so the D-INT-45 probe with GetMethodID (slot
// 33, instance methods only) returned NULL + NoSuchMethodError for
// all three on device -- the 13th/14th logs' "not declared, skipped"
// -- while the fake's GetMethodID returned ids for any name and hid
// it. Use this helper for static-method probes only.
static void* td_jni_get_static_method_id(void* env, void* clazz,
                                         const char* name, const char* sig) {
  typedef void* (*Fn)(void*, void*, const char*, const char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_STATIC_METHOD_ID, Fn);
  return f == NULL ? NULL : f(env, clazz, name, sig);
}

// 第 4 阶段 B1-1：GetStaticFieldID（槽 144）与 GetStaticIntField
// （槽 150）——读 Build.VERSION.SDK_INT 与
// android.R$drawable.ic_dialog_info 用（见 td_jni_read_static_int）。
// 与 td_jni_get_static_method_id 同款固定原型。
static void* td_jni_get_static_field_id(void* env, void* clazz,
                                        const char* name, const char* sig) {
  typedef void* (*Fn)(void*, void*, const char*, const char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_STATIC_FIELD_ID, Fn);
  return f == NULL ? NULL : f(env, clazz, name, sig);
}

static int32_t td_jni_get_static_int_field(void* env, void* clazz,
                                           void* field) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_STATIC_INT_FIELD, Fn);
  return f == NULL ? -1 : f(env, clazz, field);
}

static void* td_jni_get_field_id(void* env, void* clazz, const char* name,
                                 const char* sig) {
  typedef void* (*Fn)(void*, void*, const char*, const char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_FIELD_ID, Fn);
  return f == NULL ? NULL : f(env, clazz, name, sig);
}

static int32_t td_jni_register_natives(void* env, void* clazz,
                                       const TdJNINativeMethod* methods,
                                       int32_t n_methods) {
  typedef int32_t (*Fn)(void*, void*, const TdJNINativeMethod*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_REGISTER_NATIVES, Fn);
  return f == NULL ? -1 : f(env, clazz, methods, n_methods);
}

static void* td_jni_get_object_class(void* env, void* obj) {
  typedef void* (*Fn)(void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_OBJECT_CLASS, Fn);
  return f == NULL ? NULL : f(env, obj);
}

static void td_jni_set_long_field(void* env, void* obj, void* field,
                                  int64_t value) {
  typedef void (*Fn)(void*, void*, void*, int64_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_LONG_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

// D-INT-66: JNI field accessors for the carrier-field helpers below.
// One wrapper per JNI slot (Get*Field 95-103, Set*Field 104-112);
// the helpers dispatch on the field descriptor's first char.
static void* td_jni_get_object_field(void* env, void* obj, void* field) {
  typedef void* (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_OBJECT_FIELD, Fn);
  return f == NULL ? NULL : f(env, obj, field);
}

static int32_t td_jni_get_boolean_field(void* env, void* obj, void* field) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_BOOLEAN_FIELD, Fn);
  return f == NULL ? 0 : f(env, obj, field);
}

static int32_t td_jni_get_byte_field(void* env, void* obj, void* field) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_BYTE_FIELD, Fn);
  return f == NULL ? 0 : f(env, obj, field);
}

static int32_t td_jni_get_char_field(void* env, void* obj, void* field) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_CHAR_FIELD, Fn);
  return f == NULL ? 0 : f(env, obj, field);
}

static int32_t td_jni_get_short_field(void* env, void* obj, void* field) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_SHORT_FIELD, Fn);
  return f == NULL ? 0 : f(env, obj, field);
}

static int32_t td_jni_get_int_field(void* env, void* obj, void* field) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_INT_FIELD, Fn);
  return f == NULL ? 0 : f(env, obj, field);
}

static int64_t td_jni_get_long_field(void* env, void* obj, void* field) {
  typedef int64_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_LONG_FIELD, Fn);
  return f == NULL ? 0 : f(env, obj, field);
}

static float td_jni_get_float_field(void* env, void* obj, void* field) {
  typedef float (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_FLOAT_FIELD, Fn);
  return f == NULL ? 0.0f : f(env, obj, field);
}

static double td_jni_get_double_field(void* env, void* obj, void* field) {
  typedef double (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_DOUBLE_FIELD, Fn);
  return f == NULL ? 0.0 : f(env, obj, field);
}

static void td_jni_set_object_field(void* env, void* obj, void* field,
                                    void* value) {
  typedef void (*Fn)(void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_OBJECT_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_boolean_field(void* env, void* obj, void* field,
                                     int32_t value) {
  typedef void (*Fn)(void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_BOOLEAN_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_byte_field(void* env, void* obj, void* field,
                                  int32_t value) {
  typedef void (*Fn)(void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_BYTE_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_char_field(void* env, void* obj, void* field,
                                  int32_t value) {
  typedef void (*Fn)(void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_CHAR_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_short_field(void* env, void* obj, void* field,
                                   int32_t value) {
  typedef void (*Fn)(void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_SHORT_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_int_field(void* env, void* obj, void* field,
                                 int32_t value) {
  typedef void (*Fn)(void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_INT_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_float_field(void* env, void* obj, void* field,
                                   float value) {
  typedef void (*Fn)(void*, void*, void*, float);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_FLOAT_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static void td_jni_set_double_field(void* env, void* obj, void* field,
                                    double value) {
  typedef void (*Fn)(void*, void*, void*, double);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_DOUBLE_FIELD, Fn);
  if (f != NULL) f(env, obj, field, value);
}

static int32_t td_jni_get_array_length(void* env, void* array) {
  typedef int32_t (*Fn)(void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_ARRAY_LENGTH, Fn);
  return f == NULL ? 0 : f(env, array);
}

static void* td_jni_get_object_array_element(void* env, void* array,
                                             int32_t index) {
  typedef void* (*Fn)(void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_OBJECT_ARRAY_ELEMENT, Fn);
  return f == NULL ? NULL : f(env, array, index);
}

static int32_t* td_jni_get_int_array_elements(void* env, void* array) {
  typedef int32_t* (*Fn)(void*, void*, unsigned char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_GET_INT_ARRAY_ELEMENTS, Fn);
  return f == NULL ? NULL : f(env, array, NULL);
}

static void td_jni_release_int_array_elements(void* env, void* array,
                                              int32_t* elems, int32_t mode) {
  typedef void (*Fn)(void*, void*, int32_t*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_RELEASE_INT_ARRAY_ELEMENTS, Fn);
  if (f != NULL) f(env, array, elems, mode);
}

static void* td_jni_call_object_method(void* env, void* obj, void* method) {
  typedef void* (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_OBJECT_METHOD, Fn);
  return f == NULL ? NULL : f(env, obj, method);
}

static unsigned char td_jni_call_boolean_method(void* env, void* obj,
                                                void* method, void* arg) {
  typedef unsigned char (*Fn)(void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_BOOLEAN_METHOD, Fn);
  return f == NULL ? 0 : f(env, obj, method, arg);
}

// D-INT-115：无参形态（View.isClickable()/isPressed() 均无参）。
static unsigned char td_jni_call_boolean_method0(void* env, void* obj,
                                                 void* method) {
  typedef unsigned char (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_BOOLEAN_METHOD, Fn);
  return f == NULL ? 0 : f(env, obj, method);
}

static void td_jni_delete_local_ref(void* env, void* obj) {
  typedef void (*Fn)(void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_DELETE_LOCAL_REF, Fn);
  if (f != NULL) f(env, obj);
}

// New helpers for the W5/W6 builtins (same fixed-prototype pattern as
// the helpers above: the varargs JNI entry is called through a fixed
// prototype, which is ABI-safe on AArch64 — the varargs land in the
// same registers).
static void* td_jni_new_string_utf(void* env, const char* s) {
  typedef void* (*Fn)(void*, const char*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_STRING_UTF, Fn);
  return f == NULL ? NULL : f(env, s);
}

// D-INT-115：NewIntArray（dispatch 探针读 getLocationOnScreen 用）。
static void* td_jni_new_int_array(void* env, int32_t len) {
  typedef void* (*Fn)(void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_INT_ARRAY, Fn);
  return f == NULL ? NULL : f(env, len);
}

static void* td_jni_new_object0(void* env, void* clazz, void* method) {
  typedef void* (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_OBJECT, Fn);
  return f == NULL ? NULL : f(env, clazz, method);
}

static void* td_jni_new_object1(void* env, void* clazz, void* method,
                                void* arg) {
  typedef void* (*Fn)(void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_OBJECT, Fn);
  return f == NULL ? NULL : f(env, clazz, method, arg);
}

// One-jlong-argument variant of td_jni_new_object1 (stage-3 W6: the
// JS shadow class's <init>(J)V takes the Tie handle as a long). Same
// fixed-prototype pattern as the helpers above.
static void* td_jni_new_object_long(void* env, void* clazz, void* method,
                                    int64_t arg) {
  typedef void* (*Fn)(void*, void*, void*, int64_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_OBJECT, Fn);
  return f == NULL ? NULL : f(env, clazz, method, arg);
}

// 第 4 阶段 B1-1：NewObject 2 参与 3 参形态（设计稿 §3.5：
// Notification.Builder(Context, String) 2 参、
// NotificationChannel(String, CharSequence, int) 3 参）。
// 与 td_jni_new_object1 同款固定原型调变参 NewObject 入口。
static void* td_jni_new_object2(void* env, void* clazz, void* method,
                                void* arg0, void* arg1) {
  typedef void* (*Fn)(void*, void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_OBJECT, Fn);
  return f == NULL ? NULL : f(env, clazz, method, arg0, arg1);
}

static void* td_jni_new_object3(void* env, void* clazz, void* method,
                                void* arg0, void* arg1, int32_t arg2) {
  typedef void* (*Fn)(void*, void*, void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_OBJECT, Fn);
  return f == NULL ? NULL : f(env, clazz, method, arg0, arg1, arg2);
}

static void* td_jni_new_object_array(void* env, int32_t len,
                                     void* elem_class, void* init) {
  typedef void* (*Fn)(void*, int32_t, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_NEW_OBJECT_ARRAY, Fn);
  return f == NULL ? NULL : f(env, len, elem_class, init);
}

static void td_jni_set_object_array_element(void* env, void* array,
                                            int32_t index, void* value) {
  typedef void (*Fn)(void*, void*, int32_t, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_SET_OBJECT_ARRAY_ELEMENT, Fn);
  if (f != NULL) f(env, array, index, value);
}

static int32_t td_jni_call_int_method(void* env, void* obj, void* method,
                                      void* arg) {
  typedef int32_t (*Fn)(void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_INT_METHOD, Fn);
  return f == NULL ? -1 : f(env, obj, method, arg);
}

// 第 4 阶段 C10：四参形态（TextToSpeech.speak(CharSequence, int,
// Bundle, String)）。与 td_jni_call_int_method 同款固定原型调变参
// JNI 入口（AArch64 上变参落在同一寄存器；host fake 的一参形态读
// 前四个实参，其余忽略，见 tests/runtime/test_runtime.c 的
// fake_call_int_method）。
static int32_t td_jni_call_int_method4(void* env, void* obj, void* method,
                                       void* arg0, int32_t arg1, void* arg2,
                                       void* arg3) {
  typedef int32_t (*Fn)(void*, void*, void*, void*, int32_t, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_INT_METHOD, Fn);
  return f == NULL ? -1 : f(env, obj, method, arg0, arg1, arg2, arg3);
}

// No-argument variant of td_jni_call_int_method (stage-3 W6:
// MotionEvent.getAction() takes no arguments). Same fixed-prototype
// pattern as the helpers above.
static int32_t td_jni_call_int_method0(void* env, void* obj, void* method) {
  typedef int32_t (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_INT_METHOD, Fn);
  return f == NULL ? -1 : f(env, obj, method);
}

// 第 3 段 W6：float 返回的 JNI 调用（MotionEvent.getX/getY）。
// Same fixed-prototype pattern as td_jni_call_int_method (the varargs
// form is called with a fixed argument list; on AArch64 the float
// return arrives in s0, converted here to a C float).
static float td_jni_call_float_method(void* env, void* obj, void* method) {
  typedef float (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_FLOAT_METHOD, Fn);
  return f == NULL ? 0.0f : f(env, obj, method);
}

static void td_jni_call_void_method(void* env, void* obj, void* method,
                                    void* arg0, int32_t arg1) {
  typedef void (*Fn)(void*, void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_VOID_METHOD, Fn);
  if (f != NULL) f(env, obj, method, arg0, arg1);
}

// No-argument variant of td_jni_call_void_method (stage-3 W6:
// JsResult.confirm() takes no arguments). Same fixed-prototype
// pattern as the helpers above.
static void td_jni_call_void_method0(void* env, void* obj, void* method) {
  typedef void (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_VOID_METHOD, Fn);
  if (f != NULL) f(env, obj, method);
}

// One-object-argument variant of td_jni_call_void_method (D-INT-47:
// Context.unregisterReceiver(BroadcastReceiver) takes exactly one
// argument). Same fixed-prototype pattern as the helpers above.
static void td_jni_call_void_method1(void* env, void* obj, void* method,
                                     void* arg0) {
  typedef void (*Fn)(void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_VOID_METHOD, Fn);
  if (f != NULL) f(env, obj, method, arg0);
}

// 第 4 阶段 B1-1：void 方法 (int, Object) 形态
// （NotificationManager.notify(int, Notification)——设计稿 §3.5：
// 现有 td_jni_call_void_method 是 (void*, int32) 顺序，与 (int,
// Object) 的寄存器顺序不符，不可复用，须新助手）。
static void td_jni_call_void_method_int_object(void* env, void* obj,
                                              void* method, int32_t arg0,
                                              void* arg1) {
  typedef void (*Fn)(void*, void*, void*, int32_t, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_VOID_METHOD, Fn);
  if (f != NULL) f(env, obj, method, arg0, arg1);
}

static void* td_jni_call_object_method2(void* env, void* obj, void* method,
                                        void* arg0, void* arg1) {
  typedef void* (*Fn)(void*, void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_OBJECT_METHOD, Fn);
  return f == NULL ? NULL : f(env, obj, method, arg0, arg1);
}

// Three-argument variant of td_jni_call_object_method2 (D-INT-46:
// Context.registerReceiver(BroadcastReceiver, IntentFilter, int),
// the API 34+ overload that takes the exported-ness flags). Same
// fixed-prototype pattern as the helpers above.
static void* td_jni_call_object_method3(void* env, void* obj, void* method,
                                        void* arg0, void* arg1,
                                        int32_t arg2) {
  typedef void* (*Fn)(void*, void*, void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_OBJECT_METHOD, Fn);
  return f == NULL ? NULL : f(env, obj, method, arg0, arg1, arg2);
}

// One-argument variant of td_jni_call_object_method2 (D-INT-42:
// ClassLoader.loadClass(String) takes exactly one argument).
static void* td_jni_call_object_method1(void* env, void* obj, void* method,
                                        void* arg0) {
  typedef void* (*Fn)(void*, void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_OBJECT_METHOD, Fn);
  return f == NULL ? NULL : f(env, obj, method, arg0);
}

// 第 4 阶段 B1-1：单 int 实参的对象返回调用
// （Notification.Builder.setSmallIcon(int) 返 Builder——返回对象型，
// 故走 CallObjectMethod 而非 CallVoidMethod；设计稿 §3.5 称
// setSmallIcon“复用现有助手”，但现有助手无 (int) 形态，见
// DEVIATIONS.md D-81）。返回值由调用方视作 Builder 续调或删局部引用。
static void* td_jni_call_object_method_int(void* env, void* obj,
                                           void* method, int32_t arg0) {
  typedef void* (*Fn)(void*, void*, void*, int32_t);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_OBJECT_METHOD, Fn);
  return f == NULL ? NULL : f(env, obj, method, arg0);
}

// D-75 H1: CallStaticObjectMethod (slot 114) — Looper.getMainLooper().
// No-argument static call; same fixed-prototype pattern as the
// helpers above (the varargs JNI entry is called with a fixed
// argument list; on AArch64 the varargs land in the same registers).
static void* td_jni_call_static_object_method(void* env, void* clazz,
                                              void* method) {
  typedef void* (*Fn)(void*, void*, void*);
  Fn f = TD_JNI_FN(env, TD_JNI_IDX_CALL_STATIC_OBJECT_METHOD, Fn);
  return f == NULL ? NULL : f(env, clazz, method);
}

// Copy a TdString's bytes into a fresh NUL-terminated buffer (for
// NewStringUTF, which takes a C string; TdString data is not
// guaranteed NUL-terminated). NULL on NULL input; panics on alloc
// failure (same contract as td_jni_copy_string). Free with free().
static char* td_cstr_from_td(const TdString* s) {
  if (s == NULL || s->data == NULL) return NULL;
  int64_t len = s->len < 0 ? 0 : s->len;
  char* copy = (char*)td_alloc(len + 1);
  if (copy == NULL) td_panic_alloc(0, 0);
  if (len > 0) memcpy(copy, s->data, (size_t)len);
  copy[len] = '\0';
  return copy;
}

// True when a Java exception is pending: clear it, record the generic
// code (stage-1 §4.5 mechanism), and report it so the caller can fall
// back to a safe default instead of propagating garbage.
static int td_jni_check_exception(void* env) {
  typedef void* (*OccFn)(void*);
  typedef void (*ClearFn)(void*);
  OccFn occ = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_OCCURRED, OccFn);
  if (occ == NULL || occ(env) == NULL) return 0;
  ClearFn clear = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_CLEAR, ClearFn);
  if (clear != NULL) clear(env);
  td_set_last_jni_error(1);
  return 1;
}

// Clear a pending exception without logging it and without setting the
// sticky last-JNI-error flag. For GetMethodID used as a declaration
// probe (D-INT-45): a missing method leaves NoSuchMethodError pending,
// but the miss is expected -- a plain NativeActivity app declares none
// of the carrier natives -- so it must neither be logged as a failure
// nor poison td_last_jni_error() for later diagnostics.
static void td_jni_clear_exception(void* env) {
  typedef void* (*OccFn)(void*);
  typedef void (*ClearFn)(void*);
  OccFn occ = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_OCCURRED, OccFn);
  if (occ == NULL || occ(env) == NULL) return;
  ClearFn clear = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_CLEAR, ClearFn);
  if (clear != NULL) clear(env);
}

// Describe a pending Java exception to the log (ART prints the
// exception + stack trace to logcat), then clear it. D-INT-29/D-INT-42:
// a JNI failure must never be swallowed without its original text —
// the 9th device log had zero TieDirect lines precisely because every
// failure path returned silently.
static void td_jni_describe_exception(void* env) {
  typedef void (*DescFn)(void*);
  typedef void (*ClearFn)(void*);
  DescFn desc = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_DESCRIBE, DescFn);
  if (desc != NULL) desc(env);
  ClearFn clear = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_CLEAR, ClearFn);
  if (clear != NULL) clear(env);
  td_set_last_jni_error(1);
}

// Like td_jni_check_exception, but prints the pending exception's
// original text and a warn line naming `what` before clearing it.
// Returns 1 when an exception was pending.
static int td_jni_check_exception_logged(void* env, const char* what) {
  typedef void* (*OccFn)(void*);
  OccFn occ = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_OCCURRED, OccFn);
  if (occ == NULL || occ(env) == NULL) return 0;
  td_log(1, "jni exception in %s:", what);
  td_jni_describe_exception(env);
  return 1;
}

// Compare a dotted class name ("java.io.IOException") with a binary
// (slash) name ("java/io/IOException"): '.' and '/' are equivalent.
static int td_dotted_equals_slashes(const char* dotted,
                                    const char* slashed) {
  if (dotted == NULL || slashed == NULL) return 0;
  while (*dotted != '\0' && *slashed != '\0') {
    char a = *dotted == '.' ? '/' : *dotted;
    if (a != *slashed) return 0;
    ++dotted;
    ++slashed;
  }
  return *dotted == '\0' && *slashed == '\0';
}

int32_t td_jni_exception_code(void* env, const TdExceptionMapping* mappings,
                              int32_t count) {
  typedef void* (*OccFn)(void*);
  typedef void (*DescFn)(void*);
  typedef void (*ClearFn)(void*);
  OccFn occ = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_OCCURRED, OccFn);
  if (occ == NULL) return 0;
  void* exc = occ(env);
  if (exc == NULL) return 0;
  // Original text first (C-2 / D-INT-29), then clear.
  DescFn desc = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_DESCRIBE, DescFn);
  if (desc != NULL) desc(env);
  ClearFn clear = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_CLEAR, ClearFn);
  if (clear != NULL) clear(env);
  int32_t code = TD_GENERIC_EXCEPTION_ERROR_CODE;
  // Resolve the class name: exc.getClass().getName(). getName is a
  // method of java/lang/Class, so it must be looked up on the Class
  // object for java/lang/Class — GetObjectClass(clazz) where clazz =
  // GetObjectClass(exc) — and called on clazz. The old code looked it
  // up on clazz itself (the exception's class) and called it on exc:
  // neither the exception class nor its superclasses (Throwable,
  // Object) declare getName, so the lookup always failed on ART and
  // the code was always the generic 1 (D-INT-91附带发现；第 4 阶段
  // C7 前置修；同 td_log_code_call_exception 的已核实查法）。getMessage
  // 不在此取（只须类名作映射；信息由调用方另行描述）。
  // Every step is NULL-checked: a failed lookup/call leaves a fresh
  // exception pending, cleared silently (the original was already
  // described above); a failed GetObjectClass likewise.
  void* clazz = td_jni_get_object_class(env, exc);
  if (clazz != NULL) {
    void* class_class = td_jni_get_object_class(env, clazz);
    if (class_class != NULL) {
      void* mid = td_jni_get_method_id(env, class_class, "getName",
                                       "()Ljava/lang/String;");
      if (mid != NULL) {
        void* name_str = td_jni_call_object_method(env, clazz, mid);
        if (name_str == NULL) {
          // Call failed: a fresh exception may be pending; clear it
          // silently (no-op when none is pending).
          td_jni_clear_exception(env);
        } else {
          typedef const char* (*CharsFn)(void*, void*, unsigned char*);
          typedef void (*RelFn)(void*, void*, const char*);
          CharsFn get_chars =
              TD_JNI_FN(env, TD_JNI_IDX_GET_STRING_UTF_CHARS, CharsFn);
          if (get_chars != NULL) {
            const char* chars = get_chars(env, name_str, NULL);
            if (chars != NULL) {
              for (int32_t i = 0; i < count; ++i) {
                if (mappings[i].binary_name != NULL &&
                    td_dotted_equals_slashes(chars,
                                             mappings[i].binary_name)) {
                  code = mappings[i].code;
                  break;
                }
              }
              RelFn rel = TD_JNI_FN(
                  env, TD_JNI_IDX_RELEASE_STRING_UTF_CHARS, RelFn);
              if (rel != NULL) rel(env, name_str, chars);
            }
          }
          td_jni_delete_local_ref(env, name_str);
        }
      } else {
        // getName lookup failed: a fresh exception is pending; clear
        // it silently (the original was already described above).
        td_jni_clear_exception(env);
      }
    } else {
      td_jni_clear_exception(env);
    }
  }
  td_set_last_jni_error(code);
  return code;
}

// Forward declaration (defined below, after td_jni_exception_code).
static char* td_jni_copy_string(void* env, void* jstr, int64_t* len_out);

// D-INT-91: capture a pending Java exception's class name + message
// with the TieDirect tag (see td_runtime.h). Called by the generated
// CallCode fail paths BEFORE the exception is cleared, because
// ExceptionDescribe alone prints under a non-TieDirect tag and is
// invisible in a TieDirect-filtered logcat — the D-INT-90 device log
// proved GetStaticMethodID returns NULL for an existing $code$0, but
// the ART text that would say WHY never appeared. The helper
// describes (ART tag, full text), clears, then extracts the class
// name + message and logs them with the TieDirect tag.
//
// Lookup correctness — do NOT copy td_jni_exception_code's pattern:
// getName is a method of java/lang/Class, so it must be looked up on
// the Class object for java/lang/Class, i.e. GetObjectClass(clazz)
// where clazz = GetObjectClass(exc), and called on clazz. Looking it
// up on clazz itself (the exception's class) or calling it on exc
// always fails: neither the exception class nor its superclasses
// (Throwable, Object) declare getName. getMessage is inherited from
// java/lang/Throwable, so it is looked up on the exception's class
// (clazz) and called on exc. Every step is NULL-checked: a lookup or
// call that fails leaves a fresh exception pending, which is cleared
// silently (the original was already described), and the log falls
// back to "?" / "(no message)".
void td_log_code_call_exception(const char* method_name,
                                const char* descriptor) {
  const char* name = method_name != NULL ? method_name : "?";
  const char* desc = descriptor != NULL ? descriptor : "?";
  void* env = td_jni_env();
  if (env == NULL) return;
  typedef void* (*OccFn)(void*);
  OccFn occ = TD_JNI_FN(env, TD_JNI_IDX_EXCEPTION_OCCURRED, OccFn);
  if (occ == NULL) return;
  void* exc = occ(env);
  if (exc == NULL) {
    td_log(1, "code call %s %s: no pending exception", name, desc);
    return;
  }
  // Original text first (ART tag), then clear so the JNI calls below
  // can run (a pending exception blocks most JNI calls).
  td_jni_describe_exception(env);
  char* class_name = NULL;
  char* message = NULL;
  void* clazz = td_jni_get_object_class(env, exc);
  if (clazz != NULL) {
    // Class name: exc.getClass().getName().
    void* class_class = td_jni_get_object_class(env, clazz);
    if (class_class != NULL) {
      typedef void* (*GetMidFn)(void*, void*, const char*, const char*);
      GetMidFn get_mid =
          TD_JNI_FN(env, TD_JNI_IDX_GET_METHOD_ID, GetMidFn);
      void* get_name = get_mid != NULL
                           ? get_mid(env, class_class, "getName",
                                     "()Ljava/lang/String;")
                           : NULL;
      if (get_name != NULL) {
        void* name_str = td_jni_call_object_method(env, clazz, get_name);
        if (name_str != NULL) {
          class_name = td_jni_copy_string(env, name_str, NULL);
          td_jni_delete_local_ref(env, name_str);
        }
      } else {
        td_jni_clear_exception(env);
      }
    }
    // Message: exc.getMessage() (inherited from Throwable).
    typedef void* (*GetMidFn2)(void*, void*, const char*, const char*);
    GetMidFn2 get_mid2 =
        TD_JNI_FN(env, TD_JNI_IDX_GET_METHOD_ID, GetMidFn2);
    void* get_msg = get_mid2 != NULL
                        ? get_mid2(env, clazz, "getMessage",
                                   "()Ljava/lang/String;")
                        : NULL;
    if (get_msg != NULL) {
      void* msg_str = td_jni_call_object_method(env, exc, get_msg);
      if (msg_str != NULL) {
        message = td_jni_copy_string(env, msg_str, NULL);
        td_jni_delete_local_ref(env, msg_str);
      }
    } else {
      td_jni_clear_exception(env);
    }
  }
  td_log(1, "code call %s %s exception: %s: %s", name, desc,
         class_name != NULL ? class_name : "?",
         message != NULL ? message : "(no message)");
  if (class_name != NULL) free(class_name);
  if (message != NULL) free(message);
}

// Returns 1 when `value` is NULL or a Java exception is pending (in
// which case the exception's original text is described and a warn
// line naming `what` is logged). Use after JNI lookups/calls whose
// failure must be diagnosable on device (D-INT-42). Unlike a
// `value == NULL || td_jni_check_exception(env)` chain, the exception
// is always checked even when the value is NULL (no short-circuit).
static int td_jni_failed(void* env, void* value, const char* what) {
  int failed = (value == NULL);
  if (td_jni_check_exception_logged(env, what)) failed = 1;
  if (failed) td_log(1, "jni failed: %s", what);
  return failed;
}

// Copy a jstring's UTF-8 bytes (fresh allocation; NULL when the
// string cannot be read). The JNI chars are released before returning.
static char* td_jni_copy_string(void* env, void* jstr, int64_t* len_out) {
  typedef int32_t (*LenFn)(void*, void*);
  typedef const char* (*CharsFn)(void*, void*, unsigned char*);
  typedef void (*RelFn)(void*, void*, const char*);
  LenFn get_len = TD_JNI_FN(env, TD_JNI_IDX_GET_STRING_UTF_LENGTH, LenFn);
  CharsFn get_chars =
      TD_JNI_FN(env, TD_JNI_IDX_GET_STRING_UTF_CHARS, CharsFn);
  if (get_len == NULL || get_chars == NULL) return NULL;
  int32_t len = get_len(env, jstr);
  if (len < 0) len = 0;
  const char* chars = get_chars(env, jstr, NULL);
  if (chars == NULL) return NULL;
  char* copy = (char*)td_alloc((int64_t)len + 1);
  if (copy == NULL) td_panic_alloc(0, 0);
  if (len > 0) memcpy(copy, chars, (size_t)len);
  copy[len] = '\0';
  RelFn rel = TD_JNI_FN(env, TD_JNI_IDX_RELEASE_STRING_UTF_CHARS, RelFn);
  if (rel != NULL) rel(env, jstr, chars);
  if (len_out != NULL) *len_out = len;
  return copy;
}

#ifdef __ANDROID__
// Resolve the app's private files dir (Context.getFilesDir) and open
// test-log.txt there (第 2 件). Every step is best-effort: any
// failure leaves the file closed and logging stays logcat-only
// (never crash, never log a failure line — the mirror is silent by
// design). The returned path is validated (non-empty, absolute).
static void td_log_file_init_from_context(void* env, void* activity) {
  if (env == NULL || activity == NULL) return;
  void* cls = td_jni_get_object_class(env, activity);
  if (td_jni_failed(env, cls, "GetObjectClass (activity)")) return;
  void* mid = td_jni_get_method_id(env, cls, "getFilesDir",
                                   "()Ljava/io/File;");
  if (td_jni_failed(env, mid, "GetMethodID Context.getFilesDir")) {
    td_jni_delete_local_ref(env, cls);
    return;
  }
  void* file = td_jni_call_object_method(env, activity, mid);
  td_jni_delete_local_ref(env, cls);
  if (file == NULL || td_jni_check_exception(env)) return;
  void* file_cls = td_jni_get_object_class(env, file);
  if (td_jni_failed(env, file_cls, "GetObjectClass (File)")) {
    td_jni_delete_local_ref(env, file);
    return;
  }
  void* amid = td_jni_get_method_id(env, file_cls, "getAbsolutePath",
                                    "()Ljava/lang/String;");
  if (td_jni_failed(env, amid, "GetMethodID File.getAbsolutePath")) {
    td_jni_delete_local_ref(env, file_cls);
    td_jni_delete_local_ref(env, file);
    return;
  }
  void* path_jstr = td_jni_call_object_method(env, file, amid);
  td_jni_delete_local_ref(env, file_cls);
  td_jni_delete_local_ref(env, file);
  if (path_jstr == NULL || td_jni_check_exception(env)) return;
  int64_t len = 0;
  char* dir = td_jni_copy_string(env, path_jstr, &len);
  td_jni_delete_local_ref(env, path_jstr);
  if (dir == NULL || len <= 0 || dir[0] != '/') {
    if (dir != NULL) free(dir);
    return;
  }
  td_log_file_open(dir);
  free(dir);
}
#endif

#ifdef __ANDROID__
jint JNI_OnLoad(JavaVM* vm, void* reserved) {
  (void)reserved;
  g_td_java_vm = (void*)vm;
  td_jni_init_cache();
  return TD_JNI_VERSION_1_6;
}
#else
int32_t JNI_OnLoad(void* vm, void* reserved) {
  (void)reserved;
  g_td_java_vm = vm;
  td_jni_init_cache();
  return TD_JNI_VERSION_1_6;
}
#endif

// JavaVMAttachArgs (NDK jni.h: version, name, group). Used when
// td_jni_env attaches a thread that GetEnv reports as detached.
typedef struct {
  int32_t version;
  const char* name;
  void* group;
} TdJavaVMAttachArgs;

// Set when td_jni_env attached THIS thread (thread-local): only such
// a thread may be detached again (td_jni_detach_current_thread). The
// main thread and any Java-originated thread get their env from
// GetEnv and are never detached.
static _Thread_local int g_td_env_attached = 0;

void* td_jni_env(void) {
  if (g_td_env != NULL) return g_td_env;
  if (g_td_java_vm == NULL) return NULL;
  // JavaVM* is a pointer to the JNIInvokeInterface* (see the enum
  // comment above): dereference once to reach the table, then index.
  void** vm_table = *(void***)g_td_java_vm;
  if (vm_table == NULL) {
    td_log(1, "jni vm table is NULL");
    return NULL;
  }
  typedef int32_t (*GetEnvFn)(void*, void**, int32_t);
  typedef int32_t (*AttachFn)(void*, void**, void*);
  GetEnvFn get_env = (GetEnvFn)vm_table[TD_JVM_IDX_GET_ENV];
  void* env = NULL;
  if (get_env != NULL) {
    int32_t rc = get_env(g_td_java_vm, &env, TD_JNI_VERSION_1_6);
    if (rc == TD_JNI_OK && env != NULL) {
      g_td_env = env;
      return env;
    }
    // Expected on a thread the VM has not attached yet (JNI_EDETACHED
    // -2); unexpected for any other code (JNI_EVERSION -3 means the
    // version itself was refused). Either way the attach below is the
    // next step, and the code is logged so the device log tells the
    // two apart.
    td_log(1, "jni GetEnv failed: %d", (int)rc);
  }
  AttachFn attach = (AttachFn)vm_table[TD_JVM_IDX_ATTACH_CURRENT_THREAD];
  if (attach != NULL) {
    TdJavaVMAttachArgs args;
    args.version = TD_JNI_VERSION_1_6;
    args.name = "TieDirect";
    args.group = NULL;
    void* attached_env = NULL;
    int32_t rc = attach(g_td_java_vm, &attached_env, &args);
    if (rc == TD_JNI_OK && attached_env != NULL) {
      g_td_env = attached_env;
      g_td_env_attached = 1;
      td_log(0, "jni thread attached");
      return attached_env;
    }
    td_log(1, "jni attach failed %d", (int)rc);
  }
  return NULL;
}

// Detach this thread from the VM, but only when td_jni_env attached
// it (g_td_env_attached). The main thread and Java-originated threads
// are never detached: their env came from GetEnv. Stage 2 spawns no
// runtime-owned threads, so nothing calls this yet; it exists for
// runtime-owned threads added later, which must call it before they
// exit (an attached thread that exits without detaching leaks its
// JNIEnv*).
void td_jni_detach_current_thread(void) {
  if (!g_td_env_attached || g_td_java_vm == NULL) return;
  void** vm_table = *(void***)g_td_java_vm;
  if (vm_table == NULL) return;
  typedef int32_t (*DetachFn)(void*);
  DetachFn detach =
      (DetachFn)vm_table[TD_JVM_IDX_DETACH_CURRENT_THREAD];
  if (detach != NULL) detach(g_td_java_vm);
  g_td_env = NULL;
  g_td_env_attached = 0;
}

// File scope (not function-static) so td_test_reset_jni can forget a
// filled cache and simulate a fresh process (D-INT-41).
static int g_td_jni_cache_ready = 0;

// Once-guard for td_register_carrier_natives (D-INT-45). Set only after
// a full pass (activity + receiver attempts); early returns on a
// missing JNIEnv/activity leave it clear so a later init retries.
static int g_td_carrier_natives_registered = 0;

// 第 3 段 W6：td_register_js_methods 的同款 once-guard（与载体表
// 一致：无 guard 时每次 td_input_init 都会重注册一遍 JS 方法——
// ART 侧重注册无害，但 init 应是幂等的，见 (5)；td_test_reset_jni
// 清掉它，与载体 guard 同步）。
static int g_td_js_methods_registered = 0;

void td_jni_init_cache(void) {
  if (g_td_jni_cache_ready) return;
  void* env = td_jni_env();
  if (env == NULL) {
    // No JVM (host runs) or the VM never arrived (D-INT-41 state):
    // slots stay zero. Loud, not silent: the 9th device log proved a
    // silent return here is indistinguishable from "never ran".
    td_log(1, "jni cache init skipped: no JNIEnv");
    return;
  }
  for (int32_t n = 0; n < TD_JNI_CACHE_COUNT; ++n) {
    const TdJniCacheItem* item = &kTdJniCacheItems[n];
    void* cls = td_jni_find_class(env, item->class_name);
    if (cls == NULL) {
      td_jni_describe_exception(env);
      td_panic("jni cache init: FindClass failed", 0, 0);
    }
    void* global = td_jni_new_global_ref(env, cls);
    if (global == NULL) {
      td_jni_describe_exception(env);
      td_panic("jni cache init: NewGlobalRef failed", 0, 0);
    }
    *kTdJniClassSlots[n] = global;
    // D-75 H1: static entries resolve with GetStaticMethodID
    // (D-INT-46); instance entries with GetMethodID as before.
    void* mid = item->is_static
                    ? td_jni_get_static_method_id(env, global,
                                                  item->method_name,
                                                  item->descriptor)
                    : td_jni_get_method_id(env, global, item->method_name,
                                           item->descriptor);
    if (mid == NULL) {
      td_jni_describe_exception(env);
      td_panic("jni cache init: GetMethodID failed", 0, 0);
    }
    *kTdJniMethodSlots[n] = mid;
    // One line per item (D-INT-42): the next device log must show
    // which method IDs were obtained, and the eight lines double as
    // the new package's identity markers (the old package logs none).
    td_log(0, "jni cache slot %d %s.%s ok", (int)n, item->class_name,
           item->method_name);
  }
  g_td_jni_cache_ready = 1;
}

void* td_jni_cached_class(int32_t slot) {
  if (slot < 0 || slot >= TD_JNI_CACHE_COUNT) return NULL;
  return *kTdJniClassSlots[slot];
}

void* td_jni_cached_method(int32_t slot) {
  if (slot < 0 || slot >= TD_JNI_CACHE_COUNT) return NULL;
  return *kTdJniMethodSlots[slot];
}

// ---------------------------------------------------------------------------
// Input pump (D-INT-26, stage-2 §5.2). Aster aui_on_input shape, design
// only: ALooper_prepare + AInputQueue_attachLooper + td_on_input;
// AKEYCODE_BACK (4) down -> ANativeActivity_finish once (g_td_finished
// guard); other KEY events fire #按键按下/#按键抬起, MOTION events fire
// #触摸按下/#触摸移动/#触摸抬起 (stage-3 W6, §7.1); every other event
// is finished unconsumed. Host builds cannot
// see a real looper: the pump no-ops when the libandroid functions
// are absent (weak symbols), and the runtime tests stub them.
// ---------------------------------------------------------------------------

static ANativeActivity* g_td_activity = NULL;
static ALooper* g_td_looper = NULL;
static AInputQueue* g_td_input_queue = NULL;

// 第 4 阶段 C6：调度器前向声明（本体在文件末尾的 C6 节；
// td_input_init / td_activity_init / td_on_input_queue_created 调用）。
//   td_task_record_ui_thread()：把当前线程记为 UI 线程（主线程，S4-C3
//     (b1)）；只记第一次，后续调用无操作（重建实例不改 UI 线程身份）。
//   td_task_ui_attach_looper(looper)：把 UI 恢复队列的 eventfd 挂到该
//     looper 上（S4-C15 (a)）；无 looper 或宿主无 ALooper_addFd 时无操作。
static void td_task_record_ui_thread(void);
static void td_task_ui_attach_looper(void* looper);
// D-75 H2: g_td_sched_lock 的前置声明（暂定定义；带初始化器的正式定
// 义仍在 C6 调度器节）。设计 §6.3：载体 Activity 全局引用与 UI
// Handler 快照的读写同持该锁——td_activity_init 的更新与
// td_task_ui_wake 的读取互斥，td_activity_jobject() 的读路径亦然。
static pthread_mutex_t g_td_sched_lock;
static volatile int g_td_finished = 0;
static void* g_td_activity_handle = NULL;
// D-INT-80: the Activity-carrier instance (android.app.Activity
// path). A global ref to the carrier Activity jobject, set by
// td_activity_init and updated on every new instance. The native
// path leaves it NULL and td_activity_jobject() falls back to
// g_td_activity->clazz.
static void* g_td_activity_jobject = NULL;

// D-75 H1 (S4-D75-5 (a)): the UI-thread Handler (android.os.Handler
// bound to Looper.getMainLooper()), built once in td_activity_init
// and kept as a global ref. The Handler is bound to the main looper
// (process-wide), not to the Activity instance, so a second activity
// instance reuses it instead of rebuilding it. NULL means "not
// built" — no JVM (host), or creation failed and the runtime runs
// degraded on the pre-existing drain points (design §6.5). H2 reads
// it in td_task_ui_wake (under g_td_sched_lock, design §6.3);
// the store below holds the same lock, so the snapshot never races
// the build.
static void* g_td_ui_handler = NULL;

// The cached UI Handler (global ref), or NULL when not built.
void* td_ui_handler(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  void* handler = g_td_ui_handler;
  pthread_mutex_unlock(&g_td_sched_lock);
  return handler;
}

#ifdef __ANDROID__
// On Android the functions come from the NDK headers (strong refs;
// the linker adds -landroid, so a missing libandroid fails the link
// instead of silently disabling the pump).
static int td_input_fns_available(void) { return 1; }
#else
static int td_input_fns_available(void) {
  return ALooper_forThread != NULL && ALooper_prepare != NULL &&
         AInputQueue_attachLooper != NULL &&
         AInputQueue_detachLooper != NULL &&
         AInputQueue_getEvent != NULL &&
         AInputQueue_preDispatchEvent != NULL &&
         AInputQueue_finishEvent != NULL &&
         AInputEvent_getType != NULL && AKeyEvent_getAction != NULL &&
         AKeyEvent_getKeyCode != NULL &&
         AMotionEvent_getAction != NULL && AMotionEvent_getX != NULL &&
         AMotionEvent_getY != NULL && ANativeActivity_finish != NULL;
}
#endif

#ifdef __ANDROID__
// The NDK callback fields take (ANativeActivity*, AInputQueue*); the
// public runtime functions take void* so the header needs no Android
// types. These shims bridge the two spellings.
static void td_on_input_queue_created_android(ANativeActivity* activity,
                                              AInputQueue* queue) {
  td_on_input_queue_created((void*)activity, (void*)queue);
}
static void td_on_input_queue_destroyed_android(ANativeActivity* activity,
                                                AInputQueue* queue) {
  td_on_input_queue_destroyed((void*)activity, (void*)queue);
}
#endif

// ---------------------------------------------------------------------------
// Native window lifecycle (D-INT-69). The runtime wired only the
// input queue + onDestroy: the app never took its ANativeWindow and
// never drew a frame, so the window stayed DRAW_PENDING — the launch
// (starting) window never dismisses and the window never reaches
// HAS_DRAWN. AOSP's own source says the input path must still work
// for an undrawn window (Layer::fillInputInfo uses canReceiveInput(),
// not isVisible(), so a layer receives input before its first
// buffer; ViewRootImpl forwards motion to the native queue
// unconditionally), so drawing alone is not proven to fix V16
// touch — but taking the window and drawing the first frame is the
// one remaining abnormal in-app state, it is what every working
// NativeActivity app does, and it is the precondition for the
// starting window to dismiss. If touch still fails after this, the
// break is confirmed device-side (dispatcher/ROM), and the next
// step is a stock NDK native-activity sample to prove it. The
// first frame is opaque black: the window shows black today
// anyway, and a View (WebView) repaints over it on its next frame.
// D-INT-73: 上面这句是错的——WebView 加载完后是静态的，不会持续
// 重绘。原生窗口与 View 层级共用同一 window surface（同一
// BufferQueue），后提交的 buffer 盖住先提交的。V8 log 实证：黑帧
// 在 14:03:15.329/332（窗口创建）与 14:03:31.445/447/451
// （redraw-needed）各绘一次，而 WebView 内容 14:03:15.364 已渲染
// 完；截图 14:03:33 时最后提交的 buffer 是 14:03:31 的黑帧，故
// 黑屏。修复：redraw 时不再绘首帧黑帧（View 应用由框架重绘 View；
// 原生侧再绘不透明黑会盖住 WebView 已渲染的内容）。创建时仍绘
// （窗口新建时 View 尚未渲染进该 surface，安全；且消启动窗口、
// 达 HAS_DRAWN，保 D-INT-69 的初衷）。
// D-INT-75: D-INT-73 的“redraw 黑帧是盖子”也被真机否了。15:01
// 的 V8 log 里首帧只出现 1 行（15:01:13.770，创建时），页面
// 15:01:13.837 才加载完——黑帧在页面渲染之前提交，redraw 黑帧
// 已无，屏幕仍黑。故 redraw 黑帧不是盖子。剩下两种可能：
// (1) 创建时那一次不透明黑首帧本身就是盖子；(2) WebView 软件
// 渲染的像素根本没到 surface。决定性实验：创建与 redraw 都不
// 再绘首帧——运行时只接管窗口（记指针、供输入泵与窗口查询用），
// 不再向 surface 提交任何 buffer。若 WebView 出现，黑帧即盖子；
// 若仍黑，黑帧无罪，下一步查 View/surface 管线。
// D-INT-78: 实验结果是黑帧无罪（15:34 复验仍黑屏），且真因已定
// （ViewRootImpl 在 RGB_565 窗口里 0 帧，与首帧无关）。故创建时
// 的首帧恢复绘制：它是 D-INT-69 为去 DRAW_PENDING 而设的，纯
// 原生活动（keytouch，无 View、无 ViewRootImpl 首绘）靠它消启
// 动窗口、拿到输入焦点；D-INT-75 把它拿掉后重打 keytouch 会丢
// 触摸。创建时仍绘的安全性见 D-INT-73（窗口新建时 View 尚未渲
// 染进该 surface；且 webview 在页面加载完后强制 invalidate/
// requestLayout，首帧是瞬态的）。redraw 时仍不绘（D-INT-73）。
// 注意：首帧本是 D-INT-69 为去 DRAW_PENDING 而绘（触摸）。本轮
// 只重打 webview-demo（不依赖触摸），keytouch-demo 不重打、
// 不受影响；若实验证实黑帧是盖子、正式修为不绘，须另案处理纯
// 原生活动的 DRAW_PENDING（例如仅无 View 时绘首帧）。
// ---------------------------------------------------------------------------
static void* g_td_native_window = NULL;

#ifdef __ANDROID__
static int td_native_window_fns_available(void) { return 1; }
#else
static int td_native_window_fns_available(void) {
  return ANativeWindow_getWidth != NULL && ANativeWindow_getHeight != NULL &&
         ANativeWindow_lock != NULL && ANativeWindow_unlockAndPost != NULL;
}
#endif

// Fill the window's current buffer with opaque black and post it.
// Unknown pixel format: skip (log), never crash. Returns 1 on a
// posted frame, 0 otherwise. (D-INT-78: restored from the D-INT-75
// removal — the experiment exonerated the frame, and pure-native
// activities need it to dismiss the starting window; see the
// header comment above.)
static int td_draw_first_frame(void* window) {
  if (window == NULL || !td_native_window_fns_available()) return 0;
  ANativeWindow* w = (ANativeWindow*)window;
  int32_t width = ANativeWindow_getWidth(w);
  int32_t height = ANativeWindow_getHeight(w);
  if (width <= 0 || height <= 0) {
    td_log(1, "native window: bad size %d x %d, skip first frame",
           (int)width, (int)height);
    return 0;
  }
  ANativeWindow_Buffer buf;
  memset(&buf, 0, sizeof(buf));
  if (ANativeWindow_lock(w, &buf, NULL) != 0 || buf.bits == NULL) {
    td_log(1, "native window: lock failed, skip first frame");
    return 0;
  }
  // The buffer's format decides the fill: RGB_565/RGB_888 black is
  // all zeros; RGBA_8888/RGBX_8888 needs an opaque alpha byte
  // (0xFF000000 per pixel) or the window stays transparent and the
  // starting window shows through. Stride is in pixels; rows are
  // filled width-wide, padding left untouched.
  int drawn = 0;
  if (buf.format == 4 /* WINDOW_FORMAT_RGB_565 */ ||
      buf.format == 3 /* WINDOW_FORMAT_RGB_888 */) {
    int bpp = (buf.format == 4) ? 2 : 3;
    for (int32_t y = 0; y < buf.height; ++y) {
      memset((char*)buf.bits + (size_t)y * (size_t)buf.stride * (size_t)bpp,
             0, (size_t)buf.width * (size_t)bpp);
    }
    drawn = 1;
  } else if (buf.format == 1 /* WINDOW_FORMAT_RGBA_8888 */ ||
             buf.format == 2 /* WINDOW_FORMAT_RGBX_8888 */) {
    for (int32_t y = 0; y < buf.height; ++y) {
      uint32_t* row = (uint32_t*)((char*)buf.bits +
                                  (size_t)y * (size_t)buf.stride * 4);
      for (int32_t x = 0; x < buf.width; ++x) row[x] = 0xFF000000u;
    }
    drawn = 1;
  } else {
    td_log(1, "native window: unknown format %d, skip first frame",
           (int)buf.format);
  }
  ANativeWindow_unlockAndPost(w);
  if (drawn) {
    td_log(0, "native window: first frame %d x %d format %d",
           (int)width, (int)height, (int)buf.format);
  }
  return drawn;
}

void* td_native_window(void) { return g_td_native_window; }

void td_on_native_window_created(void* activity, void* window) {
  (void)activity;
  if (window == NULL) return;
  g_td_native_window = window;
  // D-INT-78: V8 root cause (device evidence 2026-12-04 17:27) —
  // ViewRootImpl renders 0 frames in a NativeActivity whose window
  // format is RGB_565 (format 4); the native surface itself is fine
  // (a red native frame presents). Both gfxinfo dumps show
  // Pipeline=Skia (Vulkan) and Total frames rendered: 0. AsterUI
  // sets RGBA_8888 explicitly at window creation
  // (ANativeWindow_setBuffersGeometry(win, 0, 0, 1), aui_impl.ast:
  // 22039) and its Views draw; TieDirect never touched the format.
  // Hypothesis: the Skia/Vulkan hardware renderer cannot draw into
  // an RGB_565 window surface, so ViewRootImpl never produces a
  // frame. Set the format BEFORE the first frame / View draw and
  // before the diagnostic log below, so the log reports the new
  // format (device criterion 1: the line must read "format 1").
  // Width/height 0 keep the current size. Weak symbol: a host build
  // without libandroid skips the call (format stays as-is, fail-open).
  // WINDOW_FORMAT_RGBA_8888 = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM
  // = 1 (NDK native_window.h / hardware_buffer.h); RGB_565 = 4.
  if (ANativeWindow_setBuffersGeometry != NULL) {
    int32_t rc = ANativeWindow_setBuffersGeometry((ANativeWindow*)window,
                                                  0, 0, 1);
    if (rc != 0) {
      td_log(1, "native window: setBuffersGeometry RGBA_8888 failed %d",
             (int)rc);
    }
  }
  // D-INT-77: log the window geometry + buffer format on creation.
  // The format was only visible in the old first-frame log (D-INT-69:
  // the device window reads RGB_565 = 4). It is the one window
  // property AsterUI explicitly sets (RGBA_8888 = 1 via
  // setBuffersGeometry) and TieDirect only started touching in
  // D-INT-78, so it belongs in every device log while V8 is
  // diagnosed. Weak symbols are NULL-checked: a host build without
  // libandroid simply skips the line.
  if (ANativeWindow_getWidth != NULL && ANativeWindow_getHeight != NULL &&
      ANativeWindow_getFormat != NULL) {
    td_log(0, "native window: %d x %d format %d",
           (int)ANativeWindow_getWidth((ANativeWindow*)window),
           (int)ANativeWindow_getHeight((ANativeWindow*)window),
           (int)ANativeWindow_getFormat((ANativeWindow*)window));
  }
  // D-INT-78: draw the creation first frame again (restored; the
  // D-INT-75 experiment exonerated it). After the D-INT-78 geometry
  // call above the buffer is RGBA_8888, so the fill is opaque black
  // 0xFF000000. Creation only — redraw stays frame-free (D-INT-73).
  td_draw_first_frame(window);
}

void td_on_native_window_destroyed(void* activity, void* window) {
  (void)activity;
  if (window == NULL) return;
  if (g_td_native_window == window) g_td_native_window = NULL;
}

void td_on_native_window_redraw_needed(void* activity, void* window) {
  (void)activity;
  if (window == NULL) return;
  g_td_native_window = window;
  // D-INT-73: redraw 时不再绘首帧黑帧（创建时仍绘，见上）。
  // View 应用由框架重绘 View；原生侧再绘不透明黑会盖住 WebView
  // 已渲染的内容（V8 真机实证：redraw 黑帧曾是盖子）。
}

#ifdef __ANDROID__
// The NDK callback fields take (ANativeActivity*, ANativeWindow*);
// the public runtime functions take void* so the header needs no
// Android types. These shims bridge the two spellings.
static void td_on_native_window_created_android(ANativeActivity* activity,
                                                ANativeWindow* window) {
  td_on_native_window_created((void*)activity, (void*)window);
}
static void td_on_native_window_destroyed_android(ANativeActivity* activity,
                                                  ANativeWindow* window) {
  td_on_native_window_destroyed((void*)activity, (void*)window);
}
static void td_on_native_window_redraw_needed_android(
    ANativeActivity* activity, ANativeWindow* window) {
  td_on_native_window_redraw_needed((void*)activity, (void*)window);
}
#endif

// Forward: resolves a carrier class by suffix swap from the Activity
// runtime class name, defined next to td_register_receiver (D-INT-42).
static void* td_carrier_class_by_suffix(void* env, void* activity_class,
                                        const char* suffix,
                                        int quiet_missing);
static void* td_carrier_receiver_class(void* env, void* activity_class,
                                       int quiet_missing);
// Forward: event args pack builder, defined with the forwarders below
// (td_on_input needs it for key/touch dispatch, stage-3 W6).
static TdArray* td_make_pack(int64_t count);
// Forward: the running Activity's jobject, defined with the JNI
// builtins below. Non-static since D-INT-56: the compiler lowers a
// $code call's activity argument to a CallBuiltin of this function
// (see td_runtime.h), so generated code can call it directly.
void* td_activity_jobject(void);
// Forward: register the backend-emitted JS interface methods
// (__td_js_methods table), defined with the JS helpers below.
static void td_register_js_methods(void);

// ---- S4-DBG：统一 SurfaceView debug 缎带（native 绘制，设计稿 §6/§7/§11） ----
// 缎带与面板各走一块独立 SurfaceView（DEX 侧 setupDebugSurface 建，
// 载体直实现 SurfaceHolder.Callback）；native 侧只按像素往两块
// surface 里画（ANativeWindow_lock / unlockAndPost，与
// td_draw_first_frame 同款调用形态）。绘制是纯内存写：不 malloc、
// 不调 JNI、不碰文件；ANativeWindow_lock 失败即跳过本帧。
// 颜色（与 Dialog 版逐项对齐，设计稿 §1.1；D-INT-114：全部按
// (R,G,B,A) 记，存进小端 RGBA_8888 缓冲时内存字节序为 [R,G,B,A]，
// SurfaceFlinger 按 byte0=R 读——旧写法把 AARRGGBB 字面量直接当
// 缓冲值写，R/B 互换、屏上缎带变蓝 (52,38,155)；TD_DBG_RGBA 按
// 缓冲字节序组 uint32：((a)<<24)|((b)<<16)|((g)<<8)|(r)。
// 缎带 (155,38,52,255)、面板暗底 (17,22,31,247)、绿 (67,209,125,255)、
// 蓝 (92,158,255,255)、橙 (255,183,77,255)、紫 (186,132,255,255)、
// 次色 (164,174,190,255)、白 (255,255,255,255)。
// 旋转用整数数学（Q16.16，cos45° = sin45° = 46341）：缎带 rect 与
// DEBUG 文字共用同一个旋转变换（方向下行 \，红斜率与白字斜率均为
// 正；画反成 / 即错，见 AsterUI 的 B2 口径）。
// 正式版（debug_build 关）DEX 不调任何 badge 入口：badge 状态的
// enabled 恒为 0，绘制入口直接 return（黄金测试的“正式版 buffer
// 全零”即此形态）。
// TD_DBG_RGBA(r,g,b,a)：按小端 RGBA_8888 缓冲字节序 [R,G,B,A]
// 组 uint32（byte0=R）。白/透明不经它（两端值相同）。
#define TD_DBG_RGBA(r, g, b, a) \
  ((((uint32_t)(a)) << 24) | (((uint32_t)(b)) << 16) | \
   (((uint32_t)(g)) << 8) | ((uint32_t)(r)))
#define TD_DBG_RIBBON_COLOR TD_DBG_RGBA(155, 38, 52, 255)
#define TD_DBG_PANEL_BG TD_DBG_RGBA(0x11, 0x16, 0x1F, 0xF7)
// 卡片底 (33,38,46,247) 是 a=0x11 的白叠在面板暗底上的 src-over
// 混合值（r=(255*17+17*247*238/255)/247≈33，g≈38，b≈46，a≈247）。
#define TD_DBG_CARD_BG TD_DBG_RGBA(0x21, 0x26, 0x2E, 0xF7)
#define TD_DBG_GREEN TD_DBG_RGBA(0x43, 0xD1, 0x7D, 0xFF)
#define TD_DBG_BLUE TD_DBG_RGBA(0x5C, 0x9E, 0xFF, 0xFF)
#define TD_DBG_ORANGE TD_DBG_RGBA(0xFF, 0xB7, 0x4D, 0xFF)
#define TD_DBG_PURPLE TD_DBG_RGBA(0xBA, 0x84, 0xFF, 0xFF)
#define TD_DBG_SECONDARY TD_DBG_RGBA(0xA4, 0xAE, 0xBE, 0xFF)
#define TD_DBG_WHITE 0xFFFFFFFFu
#define TD_DBG_TRANSPARENT 0x00000000u
#define TD_DBG_COS45_Q16 46341
#define TD_DBG_SIN45_Q16 46341

// Native badge 状态（设计稿 §5.1：唯一事实来源；DEX 侧不再存展开
// 标志）。两 ANativeWindow* 指针初始 NULL；surfaceCreated 存、
// surfaceDestroyed 释 + 置 NULL（幂等）、td_on_destroy 兜底。
typedef struct TdDbgState {
  float density;
  int32_t width_px;
  int32_t height_px;
  int32_t expanded;
  int32_t fps;
  int32_t frame_max_ms;
  int32_t enabled;  // nativeOnDebugSetup 调过才为 1
  ANativeWindow* ribbon_window;
  ANativeWindow* panel_window;
} TdDbgState;

static TdDbgState g_td_dbg;

// badge 通路的函数可用性（与 td_native_window_fns_available 同款
// 形态：Android 上是强符号、恒可用；host 上弱符号为 NULL 时
// fail-open——Android 编译时对强符号的 NULL 比较是 -Werror 的
// tautological-pointer-compare，故不用直比，改走本 helper）。
#ifdef __ANDROID__
static int td_dbg_have_lock_fns(void) { return 1; }
static int td_dbg_have_surface_fns(void) { return 1; }
#else
static int td_dbg_have_lock_fns(void) {
  return ANativeWindow_lock != NULL &&
         ANativeWindow_unlockAndPost != NULL;
}
static int td_dbg_have_surface_fns(void) {
  return ANativeWindow_fromSurface != NULL &&
         ANativeWindow_release != NULL &&
         ANativeWindow_setBuffersGeometry != NULL;
}
#endif

// Test-only: forget the badge state（密度/尺寸/展开标志/fps 与两窗
// 口指针置 NULL，不 release——调用方须先走 surfaceDestroyed 兜底
// 释放；只供黄金测试在同一进程里复位，应用代码永不调）。
void td_dbg_test_reset(void) {
  memset(&g_td_dbg, 0, sizeof(g_td_dbg));
}

// 字号换算（设计稿 §6.3）：px = sp × density 后取最近的 8px 整数
// 倍（位图字形 8x8）；1x 用于 ≤11sp、2x 用于 14–18sp（160dpi 下）。
static int32_t td_dbg_text_scale(float sp, float density) {
  int32_t s = (int32_t)(sp * density / 8.0f + 0.5f);
  return s < 1 ? 1 : s;
}

static void td_dbg_put_pixel(TdDbgPixels* px, int32_t x, int32_t y,
                             uint32_t color) {
  if (px == NULL || px->bits == NULL) return;
  if (x < 0 || y < 0 || x >= px->width || y >= px->height) return;
  px->bits[(size_t)y * (size_t)px->stride + (size_t)x] = color;
}

static void td_dbg_fill_rect(TdDbgPixels* px, int32_t x, int32_t y,
                             int32_t w, int32_t h, uint32_t color) {
  int32_t x0, y0, x1, y1, yy, xx;
  if (px == NULL || px->bits == NULL || w <= 0 || h <= 0) return;
  x0 = x < 0 ? 0 : x;
  y0 = y < 0 ? 0 : y;
  x1 = x + w > px->width ? px->width : x + w;
  y1 = y + h > px->height ? px->height : y + h;
  for (yy = y0; yy < y1; ++yy) {
    uint32_t* row = px->bits + (size_t)yy * (size_t)px->stride;
    for (xx = x0; xx < x1; ++xx) row[xx] = color;
  }
}

static int32_t td_dbg_text_width(const char* text, int32_t scale) {
  if (text == NULL) return 0;
  return (int32_t)strlen(text) * 8 * scale;
}

// 水平文本：(x, y) 为左上角（像素）；逐字形点亮，不清底（调用方
// 先填底色）。D-INT-114 加粗：每个置位字形像素向右多画一列
// （bold_row = row | (row >> 1)，bit7 为最左列），不改字形表。
static void td_dbg_draw_text(TdDbgPixels* px, int32_t x, int32_t y,
                             int32_t scale, uint32_t color,
                             const char* text) {
  int32_t cx;
  const char* p;
  int32_t gy, gx;
  if (px == NULL || text == NULL || scale < 1) return;
  cx = x;
  for (p = text; *p != '\0'; ++p) {
    const uint8_t* g = td_dbg_glyph((unsigned char)*p);
    for (gy = 0; gy < 8; ++gy) {
      uint8_t row = g[gy];
      uint8_t bold_row = (uint8_t)(row | (row >> 1));
      for (gx = 0; gx < 8; ++gx) {
        if (((bold_row >> (7 - gx)) & 1u) == 0) continue;
        td_dbg_fill_rect(px, cx + gx * scale, y + gy * scale, scale,
                         scale, color);
      }
    }
    cx += 8 * scale;
  }
}

// 旋转文本：字形像素逐点绕 (cx, cy) 旋 +45°（Q16.16；屏幕坐标 y
// 朝下，公式即视觉顺时针 45°，方向下行 \）。(x, y) 为未旋转坐标
// 系下的文本左上角；调用方先算好起点，使整行文字以缎带中心为中点。
// D-INT-114 加粗：与 td_dbg_draw_text 同款 bold_row，不改字形表。
static void td_dbg_draw_text_rotated(TdDbgPixels* px, int32_t x, int32_t y,
                                     int32_t cx, int32_t cy, int32_t scale,
                                     uint32_t color, const char* text) {
  int32_t ox;
  const char* p;
  int32_t gy, gx, sy, sx;
  if (px == NULL || text == NULL || scale < 1) return;
  ox = x;
  for (p = text; *p != '\0'; ++p) {
    const uint8_t* g = td_dbg_glyph((unsigned char)*p);
    for (gy = 0; gy < 8; ++gy) {
      uint8_t row = g[gy];
      uint8_t bold_row = (uint8_t)(row | (row >> 1));
      for (gx = 0; gx < 8; ++gx) {
        if (((bold_row >> (7 - gx)) & 1u) == 0) continue;
        for (sy = 0; sy < scale; ++sy) {
          for (sx = 0; sx < scale; ++sx) {
            int32_t lx = ox + gx * scale + sx;
            int32_t ly = y + gy * scale + sy;
            int32_t dx = lx - cx;
            int32_t dy = ly - cy;
            int32_t rx =
                cx + (dx * TD_DBG_COS45_Q16 - dy * TD_DBG_SIN45_Q16) /
                         65536;
            int32_t ry =
                cy + (dx * TD_DBG_SIN45_Q16 + dy * TD_DBG_COS45_Q16) /
                         65536;
            td_dbg_put_pixel(px, rx, ry, color);
          }
        }
      }
    }
    ox += 8 * scale;
  }
}

// 缎带帧：buffer 为缎带 SurfaceView 的 surface 尺寸（86dp × density）。
// 先整块填透明，再画旋转后的缎带 rect（104×16dp）与白字 DEBUG
// （D-INT-114：11sp → 14sp，密度 3.0 时 scale 4→5，文字 200×40px，
// 落在 312×48px 斜带内；同享渲染器侧加粗）。缎带 rect 中心在
// surface 局部坐标 (43dp, 43dp)——surface 正中（D-INT-115）：
// SurfaceView 框子以 (W-30dp, 30dp) 为中心（HuxerUI 同款，见
// carrier_templates.cpp），框内中心即屏上中心；旧 (34dp, 8dp)
// 离顶仅 8dp，104dp 带子斜伸 37dp、文字上端伸至约 -14dp，带顶与
// 文字 "DE" 画到 surface 外被裁（真机只见 "BUG"）。新中心下带子
// 纵伸 0.6–85.4dp、文字 16.8–69.2dp，全在 surface 内；屏上带子
// 顶端 -12.4dp 由屏幕角裁（与 HuxerUI 一致），文字 y 3.8–56.2dp
// 全文在屏内可认。
void td_dbg_draw_ribbon_pixels(TdDbgPixels* px, float density) {
  int32_t cx, cy, rw, rh, u, v;
  int32_t scale, tw, th;
  const char* text = "DEBUG";
  if (px == NULL || px->bits == NULL) return;
  if (!g_td_dbg.enabled) return;  // 正式版：绘制入口直接 return
  if (density <= 0.0f) density = 1.0f;
  for (int32_t y = 0; y < px->height; ++y) {
    uint32_t* row = px->bits + (size_t)y * (size_t)px->stride;
    for (int32_t x = 0; x < px->width; ++x) row[x] = TD_DBG_TRANSPARENT;
  }
  cx = (int32_t)(43.0f * density + 0.5f);
  cy = (int32_t)(43.0f * density + 0.5f);
  rw = (int32_t)(104.0f * density + 0.5f);
  rh = (int32_t)(16.0f * density + 0.5f);
  for (v = -rh / 2; v <= rh / 2; ++v) {
    for (u = -rw / 2; u <= rw / 2; ++u) {
      int32_t rx =
          cx + (u * TD_DBG_COS45_Q16 - v * TD_DBG_SIN45_Q16) / 65536;
      int32_t ry =
          cy + (u * TD_DBG_SIN45_Q16 + v * TD_DBG_COS45_Q16) / 65536;
      td_dbg_put_pixel(px, rx, ry, TD_DBG_RIBBON_COLOR);
    }
  }
  scale = td_dbg_text_scale(14.0f, density);  // D-INT-114：11sp → 14sp
  tw = td_dbg_text_width(text, scale);
  th = 8 * scale;
  td_dbg_draw_text_rotated(px, cx - tw / 2, cy - th / 2, cx, cy, scale,
                           TD_DBG_WHITE, text);
}

// 指标卡：label/value/detail 三行，卡内边距 6dp。
static void td_dbg_draw_card(TdDbgPixels* px, int32_t x, int32_t y,
                             int32_t w, int32_t h, float density,
                             const char* label, uint32_t label_color,
                             const char* value, const char* detail) {
  int32_t pad = (int32_t)(6.0f * density + 0.5f);
  int32_t gap = (int32_t)(2.0f * density + 0.5f);
  int32_t label_scale = td_dbg_text_scale(10.0f, density);
  int32_t value_scale = td_dbg_text_scale(18.0f, density);
  int32_t detail_scale = td_dbg_text_scale(10.0f, density);
  int32_t ly = y + pad;
  int32_t vy = ly + 8 * label_scale + gap;
  int32_t dy = vy + 8 * value_scale + gap;
  td_dbg_fill_rect(px, x, y, w, h, TD_DBG_CARD_BG);
  td_dbg_draw_text(px, x + pad, ly, label_scale, label_color, label);
  td_dbg_draw_text(px, x + pad, vy, value_scale, TD_DBG_WHITE, value);
  td_dbg_draw_text(px, x + pad, dy, detail_scale, TD_DBG_SECONDARY,
                   detail);
}

// 面板帧：buffer 为面板 SurfaceView 的 surface 尺寸（288×208dp）。
// 布局（dp）：边距 12；头 20；行间距 8；卡高 60；脚注 14。
void td_dbg_draw_panel_pixels(TdDbgPixels* px, float density, int32_t fps,
                              int32_t frame_max_ms, int32_t win_w_px,
                              int32_t win_h_px) {
  int32_t pad, gap, header_h, card_h, card_gap, footer_h;
  int32_t header_y, row1_y, row2_y, footer_y;
  int32_t card_w, card_x2;
  int32_t title_scale, live_scale, foot_scale;
  int32_t dot, ty, lx;
  char fps_text[32];
  char frame_text[32];
  char frame_detail[32];
  char foot[64];
  if (px == NULL || px->bits == NULL) return;
  if (!g_td_dbg.enabled) return;  // 正式版：绘制入口直接 return
  if (density <= 0.0f) density = 1.0f;
  for (int32_t y = 0; y < px->height; ++y) {
    uint32_t* row = px->bits + (size_t)y * (size_t)px->stride;
    for (int32_t x = 0; x < px->width; ++x) row[x] = TD_DBG_PANEL_BG;
  }
  pad = (int32_t)(12.0f * density + 0.5f);
  gap = (int32_t)(8.0f * density + 0.5f);
  header_h = (int32_t)(20.0f * density + 0.5f);
  card_h = (int32_t)(60.0f * density + 0.5f);
  card_gap = gap;
  footer_h = (int32_t)(14.0f * density + 0.5f);
  header_y = pad;
  row1_y = header_y + header_h + gap;
  row2_y = row1_y + card_h + card_gap;
  footer_y = row2_y + card_h + gap;
  // ---- 头：绿点 8×8dp + 标题 + LIVE（推到右端） ----
  dot = (int32_t)(8.0f * density + 0.5f);
  td_dbg_fill_rect(px, pad, header_y + (header_h - dot) / 2, dot, dot,
                   TD_DBG_GREEN);
  title_scale = td_dbg_text_scale(14.0f, density);
  ty = header_y + (header_h - 8 * title_scale) / 2;
  td_dbg_draw_text(px, pad + dot + gap, ty, title_scale, TD_DBG_WHITE,
                   "TieDirect Performance");
  live_scale = td_dbg_text_scale(9.0f, density);
  lx = px->width - pad - td_dbg_text_width("LIVE", live_scale);
  td_dbg_draw_text(px, lx, header_y + (header_h - 8 * live_scale) / 2,
                   live_scale, TD_DBG_GREEN, "LIVE");
  // ---- 卡值（S4-DBG-6：FRAME 卡的值是 1 秒窗口的 frame_max_last） ----
  if (fps <= 0) {
    snprintf(fps_text, sizeof(fps_text), "Idle");
  } else {
    snprintf(fps_text, sizeof(fps_text), "%d", (int)fps);
  }
  if (fps <= 0 && frame_max_ms <= 0) {
    snprintf(frame_text, sizeof(frame_text), "--");
    snprintf(frame_detail, sizeof(frame_detail), "No painted frames");
  } else {
    snprintf(frame_text, sizeof(frame_text), "%d ms", (int)frame_max_ms);
    snprintf(frame_detail, sizeof(frame_detail), "Max %d ms",
             (int)frame_max_ms);
  }
  card_w = (px->width - 2 * pad - card_gap) / 2;
  card_x2 = pad + card_w + card_gap;
  td_dbg_draw_card(px, pad, row1_y, card_w, card_h, density, "FPS",
                   TD_DBG_GREEN, fps_text, "Painted frames/s");
  td_dbg_draw_card(px, card_x2, row1_y, card_w, card_h, density, "FRAME",
                   TD_DBG_BLUE, frame_text, frame_detail);
  td_dbg_draw_card(px, pad, row2_y, card_w, card_h, density, "BLIT",
                   TD_DBG_ORANGE, "--", "blit frames");
  td_dbg_draw_card(px, card_x2, row2_y, card_w, card_h, density, "CMDS",
                   TD_DBG_PURPLE, "--", "draw commands");
  // ---- 脚注：Blit --% / <W> x <H>（窗口像素尺寸） ----
  snprintf(foot, sizeof(foot), "Blit --%% / %d x %d", (int)win_w_px,
           (int)win_h_px);
  foot_scale = td_dbg_text_scale(10.0f, density);
  td_dbg_draw_text(px, pad,
                   footer_y + (footer_h - 8 * foot_scale) / 2, foot_scale,
                   TD_DBG_SECONDARY, foot);
}

// 窗口级绘制：lock → 像素函数 → unlockAndPost。返回 1 表已提交，
// 0 表跳过（指针空、弱符号 NULL、lock 失败、格式非 RGBA_8888）。
// 首画前整块 buffer 填透明（设计稿 §3.3：lock 给的 buffer 可能含
// 旧内容，不填会漏出上一帧的残影）；像素函数本身亦先填底色，双
// 保险。
static int td_dbg_draw_window(ANativeWindow* win, int32_t kind) {
  ANativeWindow_Buffer buf;
  TdDbgPixels px;
  int32_t y, x;
  if (win == NULL) return 0;
  if (!g_td_dbg.enabled) return 0;
  if (!td_dbg_have_lock_fns()) return 0;
  memset(&buf, 0, sizeof(buf));
  if (ANativeWindow_lock(win, &buf, NULL) != 0 || buf.bits == NULL) {
    td_log(1, "dbg: lock failed, skip frame");
    return 0;
  }
  if (buf.format != 1 /* WINDOW_FORMAT_RGBA_8888 */) {
    td_log(1, "dbg: unexpected format %d, skip frame", (int)buf.format);
    ANativeWindow_unlockAndPost(win);
    return 0;
  }
  px.bits = (uint32_t*)buf.bits;
  px.width = buf.width;
  px.height = buf.height;
  px.stride = buf.stride;
  for (y = 0; y < buf.height; ++y) {
    uint32_t* row = px.bits + (size_t)y * (size_t)px.stride;
    for (x = 0; x < buf.width; ++x) row[x] = TD_DBG_TRANSPARENT;
  }
  if (kind == 0) {
    td_dbg_draw_ribbon_pixels(&px, g_td_dbg.density);
  } else {
    td_dbg_draw_panel_pixels(&px, g_td_dbg.density, g_td_dbg.fps,
                             g_td_dbg.frame_max_ms, g_td_dbg.width_px,
                             g_td_dbg.height_px);
  }
  ANativeWindow_unlockAndPost(win);
  return 1;
}

static ANativeWindow** td_dbg_window_slot(int32_t kind) {
  if (kind == 0) return &g_td_dbg.ribbon_window;
  if (kind == 1) return &g_td_dbg.panel_window;
  return NULL;
}

// 释放一路窗口（幂等：指针已 NULL 时无操作；release 后立即置 NULL）。
static void td_dbg_release_window(int32_t kind) {
  ANativeWindow** slot = td_dbg_window_slot(kind);
  if (slot == NULL || *slot == NULL) return;
  if (!td_dbg_have_surface_fns()) {  // host 无 libandroid：丢指针，不崩
    *slot = NULL;
    return;
  }
  ANativeWindow_release(*slot);
  *slot = NULL;
}

// ---- 7 个 badge native 入口（设计稿 §4.2；签名先定死） ----
// JNI 约定：首参 env、次参 clazz（static native），与 td_on_touch_event
// 同款 void* 形态；handle 本入口不直接用（DEX 侧按既有形态传
// mNativeHandle，native 状态是进程级单例）。
void td_on_debug_setup(void* env, void* clazz, int64_t handle,
                       float density, int32_t width_px, int32_t height_px) {
  (void)env;
  (void)clazz;
  (void)handle;
  g_td_dbg.density = density;
  g_td_dbg.width_px = width_px;
  g_td_dbg.height_px = height_px;
  g_td_dbg.enabled = 1;
}

void td_on_debug_surface_created(void* env, void* clazz, int64_t handle,
                                 int32_t kind, void* surface) {
  ANativeWindow* win;
  ANativeWindow** slot;
  (void)clazz;
  (void)handle;
  if (env == NULL || surface == NULL) return;
  if (!td_dbg_have_surface_fns()) return;  // host 构建无 libandroid：
  // badge 通路 fail-open，不画、不崩。
  win = ANativeWindow_fromSurface(env, surface);
  if (win == NULL) return;  // surface 已失效，不存指针
  slot = td_dbg_window_slot(kind);
  if (slot == NULL) {  // 未知 kind：不存，立即释放，不漏
    ANativeWindow_release(win);
    return;
  }
  if (*slot != NULL) td_dbg_release_window(kind);  // 重建：先释旧窗口
  *slot = win;
  // D-INT-114 补轮诊断：kind 0=缎带、1=面板；本行只在窗口确实存下
  // 时打（surface 已失效 / 未知 kind 时不打）。
  td_log(0, "dbg surface created kind=%d", (int)kind);
  ANativeWindow_setBuffersGeometry(win, 0, 0, 1);  // RGBA_8888
  td_dbg_draw_window(win, kind);  // 画当前内容（缎带全画；面板按
  // 当前展开标志与最新值画——收起时 surface 不存在，到不了这里）
}

void td_on_debug_surface_changed(void* env, void* clazz, int64_t handle,
                                 int32_t kind, int32_t width,
                                 int32_t height) {
  ANativeWindow** slot;
  (void)env;
  (void)clazz;
  (void)handle;
  slot = td_dbg_window_slot(kind);
  if (slot == NULL || *slot == NULL) return;
  // D-INT-114 补轮诊断：kind 0=缎带、1=面板。
  td_log(0, "dbg surface changed kind=%d %dx%d", (int)kind, (int)width,
         (int)height);
  if (td_dbg_have_surface_fns()) {
    ANativeWindow_setBuffersGeometry(*slot, 0, 0, 1);
  }
  td_dbg_draw_window(*slot, kind);  // 尺寸变化时重设几何 + 重画
}

void td_on_debug_surface_destroyed(void* env, void* clazz, int64_t handle,
                                   int32_t kind) {
  (void)env;
  (void)clazz;
  (void)handle;
  // D-INT-114 补轮诊断：kind 0=缎带、1=面板；释放幂等，重复调也打。
  td_log(0, "dbg surface destroyed kind=%d", (int)kind);
  td_dbg_release_window(kind);  // 幂等：重复调无操作
}

void td_on_debug_frame(void* env, void* clazz, int64_t handle, int32_t fps,
                       int32_t frame_max_ms) {
  (void)env;
  (void)clazz;
  (void)handle;
  g_td_dbg.fps = fps;
  g_td_dbg.frame_max_ms = frame_max_ms;
  // S4-DBG-6：只在 1 秒窗口结束时推送；展开且面板 surface 存在时
  // 重画面板并打一行 log（V-DBG-4 的判据）；收起时不打、不画。
  if (g_td_dbg.expanded && g_td_dbg.panel_window != NULL) {
    td_log(0, "dbg fps=%d frame_max=%d ms", (int)fps,
           (int)frame_max_ms);
    td_dbg_draw_window(g_td_dbg.panel_window, 1);
  }
}

unsigned char td_dbg_toggle(void* env, void* clazz, int64_t handle) {
  (void)env;
  (void)clazz;
  (void)handle;
  g_td_dbg.expanded = g_td_dbg.expanded ? 0 : 1;
  // D-INT-114 补轮诊断：onClick 唯一调用方（DEX 模板
  // carrier_templates.cpp  build_debug_on_click），本行即 onClick 已
  // 触发的证据；返回值 = 新展开态（1=展开、0=收起）。
  td_log(0, "dbg onclick toggle expanded=%d", (int)g_td_dbg.expanded);
  return (unsigned char)(g_td_dbg.expanded ? 1 : 0);
}

unsigned char td_dbg_is_expanded(void* env, void* clazz, int64_t handle) {
  (void)env;
  (void)clazz;
  (void)handle;
  return (unsigned char)(g_td_dbg.expanded ? 1 : 0);
}

// D-INT-115：dispatch 探针——DEX dispatchTouchEvent 在调 super 后调本
// 入口（仅触摸分发；按键分发不调），记 super 返回值与缎带 View 的屏上
// 矩形/命中态，供真机判定点按与滑动的去向。只记 DOWN/UP（MOVE 不记，
// 免刷 log）；ribbon 字段未写（旧 DEX）时只记 super。探针内任何 JNI
// 失败都静默降级（记 ribbon=null 或 -1 缺省值），绝不向上传异常。
// super 语义（设计稿 §4.3）：0 = super 未调（native 返 0）或 super
// 返 false（View 树无人消费）；1 = 某 View 消费了此次点按。
void td_on_debug_dispatch_probe(void* env, void* clazz, void* activity,
                                void* event, int32_t super_result) {
  void* mid;
  int32_t action = -1;
  float fx = 0.0f, fy = 0.0f;
  void* ribbon_view = NULL;
  (void)clazz;
  if (env == NULL || activity == NULL || event == NULL) return;
  mid = td_jni_cached_method(TD_JNI_CACHE_MOTION_EVENT_GET_ACTION);
  if (mid == NULL) {
    void* ev_cls = td_jni_get_object_class(env, event);
    if (ev_cls != NULL) {
      mid = td_jni_get_method_id(env, ev_cls, "getAction", "()I");
      td_jni_delete_local_ref(env, ev_cls);
    }
  }
  if (mid == NULL) return;
  action = td_jni_call_int_method0(env, event, mid);
  if (td_jni_check_exception(env)) return;
  if (action != 0 && action != 1) return;  // 只记 DOWN/UP
  {
    void* ev_cls = td_jni_get_object_class(env, event);
    if (ev_cls != NULL) {
      void* get_x = td_jni_get_method_id(env, ev_cls, "getX", "()F");
      void* get_y = td_jni_get_method_id(env, ev_cls, "getY", "()F");
      if (get_x != NULL && get_y != NULL) {
        fx = td_jni_call_float_method(env, event, get_x);
        if (!td_jni_check_exception(env))
          fy = td_jni_call_float_method(env, event, get_y);
        td_jni_check_exception(env);
      }
      td_jni_delete_local_ref(env, ev_cls);
    }
  }
  {
    void* act_cls = td_jni_get_object_class(env, activity);
    if (act_cls != NULL) {
      void* fid = td_jni_get_field_id(env, act_cls, "__td_dbg_ribbon_sv",
                                      "Landroid/view/SurfaceView;");
      td_jni_clear_exception(env);  // 旧 DEX 无此字段：不报错，只记 null
      if (fid != NULL)
        ribbon_view = td_jni_get_object_field(env, activity, fid);
      td_jni_delete_local_ref(env, act_cls);
    }
  }
  if (ribbon_view == NULL) {
    td_log(0, "dbg dispatch action=%d (%d, %d) super=%d ribbon=null",
           (int)action, (int)fx, (int)fy, (int)super_result);
    return;
  }
  {
    int32_t sx = -1, sy = -1, w = -1, h = -1;
    int32_t clickable = -1, pressed = -1, vis = -1;
    void* view_cls = td_jni_get_object_class(env, ribbon_view);
    if (view_cls != NULL) {
      void* loc_mid = td_jni_get_method_id(env, view_cls,
                                           "getLocationOnScreen", "([I)V");
      void* w_mid = td_jni_get_method_id(env, view_cls, "getWidth", "()I");
      void* h_mid = td_jni_get_method_id(env, view_cls, "getHeight", "()I");
      void* c_mid =
          td_jni_get_method_id(env, view_cls, "isClickable", "()Z");
      void* p_mid = td_jni_get_method_id(env, view_cls, "isPressed", "()Z");
      void* v_mid =
          td_jni_get_method_id(env, view_cls, "getVisibility", "()I");
      if (loc_mid != NULL) {
        void* arr = td_jni_new_int_array(env, 2);
        if (arr != NULL) {
          td_jni_call_void_method1(env, ribbon_view, loc_mid, arr);
          if (!td_jni_check_exception(env)) {
            int32_t* elems = td_jni_get_int_array_elements(env, arr);
            if (elems != NULL) {
              sx = elems[0];
              sy = elems[1];
              td_jni_release_int_array_elements(env, arr, elems, 0);
            }
          }
          td_jni_delete_local_ref(env, arr);
        }
      }
      if (w_mid != NULL)
        w = td_jni_call_int_method0(env, ribbon_view, w_mid);
      if (h_mid != NULL)
        h = td_jni_call_int_method0(env, ribbon_view, h_mid);
      if (c_mid != NULL)
        clickable = td_jni_call_boolean_method0(env, ribbon_view, c_mid);
      if (p_mid != NULL)
        pressed = td_jni_call_boolean_method0(env, ribbon_view, p_mid);
      if (v_mid != NULL)
        vis = td_jni_call_int_method0(env, ribbon_view, v_mid);
      td_jni_check_exception(env);
      td_jni_delete_local_ref(env, view_cls);
    }
    td_log(0,
           "dbg dispatch action=%d (%d, %d) super=%d "
           "ribbon=screen(%d,%d) %dx%d clickable=%d pressed=%d vis=%d",
           (int)action, (int)fx, (int)fy, (int)super_result, (int)sx,
           (int)sy, (int)w, (int)h, (int)clickable, (int)pressed, (int)vis);
  }
  td_jni_delete_local_ref(env, ribbon_view);
  td_jni_check_exception(env);  // 收尾：清掉探针内残留异常，不向上传
}

// Register the carrier classes' native methods with the VM (D-INT-45).
// The twenty-eight entries below are the complete set of native methods in
// the emitted DEX, read from carrier_templates.cpp + the DEX method
// table and cross-checked against the .so's exported Java_* symbols:
//   TieDirectActivity.nativeOnPermissionResult(JI[Ljava/lang/String;[I)V
//   TieDirectActivity.nativeOnActivityResult(JIILandroid/content/Intent;)V
//   TieDirectActivity.nativeOnDestroy(Landroid/app/Activity;)V
//   TieDirectActivity.nativeOnTouchEvent(JLandroid/view/MotionEvent;)Z
//   TieDirectActivity.nativeOnKeyEvent(JLandroid/view/KeyEvent;)Z
//   TieDirectActivity.nativeOnTaskEvent(JIJ)V
//   TieDirectActivity.nativeOnUiResume()V
//   TieDirectReceiver.nativeOnBroadcast(JLjava/lang/String;Landroid/content/Intent;)V
//   TieDirectWebViewClient.nativeOnPageFinished(JLandroid/webkit/WebView;
//     Ljava/lang/String;)V
//   TieDirectWebViewClient.nativeOnReceivedError(JLandroid/webkit/WebView;
//     ILjava/lang/String;Ljava/lang/String;)V
//   TieDirectWebViewClient.nativeShouldOverrideUrlLoading(JLandroid/webkit/
//     WebView;Ljava/lang/String;)Z
//   TieDirectWebChromeClient.nativeOnProgressChanged(JLandroid/webkit/
//     WebView;I)V
//   TieDirectWebChromeClient.nativeOnJsAlert(JLandroid/webkit/WebView;
//     Ljava/lang/String;Ljava/lang/String;Landroid/webkit/JsResult;)Z
//   TieDirectWebChromeClient.nativeOnJsConfirm(JLandroid/webkit/WebView;
//     Ljava/lang/String;Ljava/lang/String;Landroid/webkit/JsResult;)Z
//   TieDirectTtsInitListener.nativeOnTtsInit(JI)V
//   TieDirectTtsInitListener.nativeOnTaskEvent(JIJ)V
//   TieDirectTtsProgressListener.nativeOnTtsStart(JLjava/lang/String;)V
//   TieDirectTtsProgressListener.nativeOnTtsDone(JLjava/lang/String;)V
//   TieDirectTtsProgressListener.nativeOnTtsError(JLjava/lang/String;)V
//   TieDirectTtsProgressListener.nativeOnTaskEvent(JIJ)V
//   TieDirectOverlayListener.nativeOnOverlayTouch(JLandroid/view/View;
//     Landroid/view/MotionEvent;)Z
//   TieDirectActivity.nativeOnDebugSetup(JFII)V (S4-DBG)
//   TieDirectActivity.nativeOnDebugSurfaceCreated(JILandroid/view/Surface;)V
//   TieDirectActivity.nativeOnDebugSurfaceChanged(JIII)V
//   TieDirectActivity.nativeOnDebugSurfaceDestroyed(JI)V
//   TieDirectActivity.nativeOnDebugFrame(JII)V
//   TieDirectActivity.nativeOnDebugToggle(J)Z
//   TieDirectActivity.nativeOnDebugIsExpanded(J)Z
// (D-INT-80: nativeOnDestroy/nativeOnTouchEvent/nativeOnKeyEvent were
// missing from this list although registered; 第 4 阶段 C13 adds the
// three nativeOnTaskEvent entries — one per task-event carrier class.)
// Each method is registered only when its class actually declares it
// (GetMethodID probe, miss = info-level skip), so a plain
// NativeActivity app -- no DEX carrier at all -- registers nothing.
// RegisterNatives hands ART the C function pointer directly, so no
// by-name lookup is needed: static registration is invisible on device
// because the .so is loaded by the framework with android_dlopen_ext in
// the class-loader namespace, never via System.loadLibrary (twelfth
// retest: UnsatisfiedLinkError on nativeOnPermissionResult after the
// dialog was answered, although llvm-nm shows the Java_* symbols in
// the .so). JNI_OnLoad cannot do this: it has no activity instance and
// the app classes are invisible to its FindClass.
// Register one template carrier class's natives (stage-3 W5): resolve
// the class by suffix swap (D-INT-42 generalized), probe each native
// with GetStaticMethodID (D-INT-45/46: miss = info-level skip after
// describing the exception), register the declared ones one by one.
// A missing class is the expected state for an app that does not use
// that carrier, so it logs an info-level skip, not a warn.
static void td_register_template_natives(void* env, void* activity_class,
                                         const char* suffix,
                                         const TdJNINativeMethod* methods,
                                         size_t count) {
  void* cls = td_carrier_class_by_suffix(env, activity_class, suffix, 1);
  if (cls == NULL) {
    td_log(0, "register natives: no %s class, skipped", suffix + 1);
    return;
  }
  for (size_t i = 0; i < count; ++i) {
    const TdJNINativeMethod* m = &methods[i];
    void* mid = td_jni_get_static_method_id(env, cls, m->name, m->signature);
    if (mid == NULL) {
      td_jni_describe_exception(env);
      td_set_last_jni_error(0);
      td_log(0, "register natives: %s not declared, skipped", m->name);
      continue;
    }
    if (td_jni_register_natives(env, cls, m, 1) == 0) {
      td_log(0, "registered native %s %s", m->name, m->signature);
    } else {
      td_jni_describe_exception(env);
      td_log(1, "register natives failed: %s", m->name);
    }
  }
  td_jni_delete_local_ref(env, cls);
}

void td_register_carrier_natives(void) {
  if (g_td_carrier_natives_registered) return;
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "register natives: no JNIEnv");
    return;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "register natives: no activity");
    return;
  }
  void* activity_class = td_jni_get_object_class(env, activity);
  if (td_jni_failed(env, activity_class, "GetObjectClass (activity)"))
    return;
  // The Activity's native methods. Each entry pairs the DEX method
  // (name + JNI signature, exactly as emitted) with the C function the
  // backend forwarder branch would have reached. The probe MUST use
  // GetStaticMethodID: the carrier natives are static (DEX
  // access_flags 0x109, public|static|native), and GetMethodID
  // resolves instance methods only -- the D-INT-45 probe with
  // GetMethodID returned NULL + NoSuchMethodError for all three on
  // device (13th/14th logs: "not declared, skipped"), which left
  // RegisterNatives uncalled and the Java callback path dead (14th
  // log: UnsatisfiedLinkError on nativeOnPermissionResult after the
  // dialog was answered).
  static const TdJNINativeMethod kActivityNatives[] = {
      {"nativeOnPermissionResult", "(JI[Ljava/lang/String;[I)V",
       (void*)td_on_permission_result},
      {"nativeOnActivityResult", "(JIILandroid/content/Intent;)V",
       (void*)td_on_activity_result},
      // D-INT-80: the Activity-carrier destroy + input natives.
      // nativeOnActivityCreate and nativeOnStart are NOT listed
      // here: their C bodies are backend-generated (the full JNI
      // entry, resp. a branch to td_on_start_dispatch_created), so
      // the runtime cannot take their address; ART resolves them
      // through the static Java_* exports the backend emits.
      {"nativeOnDestroy", "(Landroid/app/Activity;)V",
       (void*)td_activity_destroy},
      {"nativeOnTouchEvent", "(JLandroid/view/MotionEvent;)Z",
       (void*)td_on_touch_event},
      {"nativeOnKeyEvent", "(JLandroid/view/KeyEvent;)Z",
       (void*)td_on_key_event},
      // 第 4 阶段 C13：任务事件通用转发（TieDirectActivity 份；
      // TTS 双监听器份见下 kTtsInitNatives/kTtsProgressNatives）。
      {"nativeOnTaskEvent", "(JIJ)V", (void*)td_on_task_event},
      // D-75 H4：UI 恢复唤醒 tick（Activity 载体专属；run() 经
      // 此入口排空 UI 恢复队列。DEX 侧只在 Activity 载体上声明，
      // NativeActivity 应用的探针 miss 即跳过——注册表“声明才注册”
      // 的既有契约）。
      {"nativeOnUiResume", "()V", (void*)td_on_ui_resume},
      // S4-DBG：debug 缎带 native（设计稿 §4.2；签名先定死）。
      // 8 个入口对应 DEX 侧的 8 个 static native 声明；两载体
      // 共用（原生载体也调，探针 miss 即跳过）。
      {"nativeOnDebugSetup", "(JFII)V", (void*)td_on_debug_setup},
      {"nativeOnDebugSurfaceCreated",
       "(JILandroid/view/Surface;)V",
       (void*)td_on_debug_surface_created},
      {"nativeOnDebugSurfaceChanged", "(JIII)V",
       (void*)td_on_debug_surface_changed},
      {"nativeOnDebugSurfaceDestroyed", "(JI)V",
       (void*)td_on_debug_surface_destroyed},
      {"nativeOnDebugFrame", "(JII)V", (void*)td_on_debug_frame},
      {"nativeOnDebugToggle", "(J)Z", (void*)td_dbg_toggle},
      {"nativeOnDebugIsExpanded", "(J)Z", (void*)td_dbg_is_expanded},
      // D-INT-115：dispatch 探针（仅 dispatchTouchEvent 在 super 后调；
      // activity + event + super 返回值；不取句柄）。
      {"nativeOnDebugDispatchProbe",
       "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V",
       (void*)td_on_debug_dispatch_probe},
  };
  for (size_t i = 0;
       i < sizeof(kActivityNatives) / sizeof(kActivityNatives[0]); ++i) {
    const TdJNINativeMethod* m = &kActivityNatives[i];
    void* mid = td_jni_get_static_method_id(env, activity_class, m->name,
                                            m->signature);
    if (mid == NULL) {
      // D-INT-46: describe the exception before clearing it, so the
      // reason is visible on device -- the 13th log only said "not
      // declared, skipped" while the methods were declared, which hid
      // the probe bug for a full round. The miss stays expected for a
      // carrier-less app, so the sticky error flag is reset to keep
      // that contract (a probe miss is not a JNI error).
      td_jni_describe_exception(env);
      td_set_last_jni_error(0);
      td_log(0, "register natives: %s not declared, skipped", m->name);
      continue;
    }
    int32_t rc = td_jni_register_natives(env, activity_class, m, 1);
    if (rc == 0) {
      td_log(0, "registered native %s %s", m->name, m->signature);
    } else {
      td_jni_describe_exception(env);
      td_log(1, "register natives failed: %s", m->name);
    }
  }
  // The receiver's native method, via the shared class resolution
  // (D-INT-42). Absent when the DEX has no receiver class: that is the
  // expected state for a carrier-less app, so the helper clears the
  // ClassNotFoundException quietly (quiet_missing=1) and this logs an
  // info-level skip instead of a warn.
  void* recv_class = td_carrier_receiver_class(env, activity_class, 1);
  if (recv_class == NULL) {
    td_log(0, "register natives: no receiver class, skipped");
  } else {
    static const TdJNINativeMethod kBroadcastNative = {
        "nativeOnBroadcast", "(JLjava/lang/String;Landroid/content/Intent;)V",
        (void*)td_on_broadcast};
    void* mid = td_jni_get_static_method_id(env, recv_class,
                                            kBroadcastNative.name,
                                            kBroadcastNative.signature);
    if (mid == NULL) {
      // D-INT-46: describe first, same as the activity probes above.
      td_jni_describe_exception(env);
      td_set_last_jni_error(0);
      td_log(0, "register natives: %s not declared, skipped",
             kBroadcastNative.name);
    } else if (td_jni_register_natives(env, recv_class, &kBroadcastNative,
                                       1) == 0) {
      td_log(0, "registered native %s %s", kBroadcastNative.name,
             kBroadcastNative.signature);
    } else {
      td_jni_describe_exception(env);
      td_log(1, "register natives failed: %s", kBroadcastNative.name);
    }
    td_jni_delete_local_ref(env, recv_class);
  }
  // Stage-3 W5: the five template carrier classes (design §4.2).
  // Signatures are exactly as emitted in carrier_templates.cpp; the
  // tables stay in sync with the template table there (the runtime
  // test cross-checks every template method against this registration).
  static const TdJNINativeMethod kWebViewClientNatives[] = {
      {"nativeOnPageFinished",
       "(JLandroid/webkit/WebView;Ljava/lang/String;)V",
       (void*)td_on_page_finished},
      {"nativeOnReceivedError",
       "(JLandroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V",
       (void*)td_on_received_error},
      {"nativeShouldOverrideUrlLoading",
       "(JLandroid/webkit/WebView;Ljava/lang/String;)Z",
       (void*)td_on_should_override_url_loading},
  };
  static const TdJNINativeMethod kWebChromeClientNatives[] = {
      {"nativeOnProgressChanged", "(JLandroid/webkit/WebView;I)V",
       (void*)td_on_progress_changed},
      {"nativeOnJsAlert",
       "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
       "Landroid/webkit/JsResult;)Z",
       (void*)td_on_js_alert},
      {"nativeOnJsConfirm",
       "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
       "Landroid/webkit/JsResult;)Z",
       (void*)td_on_js_confirm},
  };
  static const TdJNINativeMethod kTtsInitNatives[] = {
      {"nativeOnTtsInit", "(JI)V", (void*)td_on_tts_init},
      // 第 4 阶段 C13：任务事件通用转发（TieDirectTtsInitListener 份）。
      {"nativeOnTaskEvent", "(JIJ)V", (void*)td_on_task_event},
  };
  static const TdJNINativeMethod kTtsProgressNatives[] = {
      {"nativeOnTtsStart", "(JLjava/lang/String;)V",
       (void*)td_on_tts_start},
      {"nativeOnTtsDone", "(JLjava/lang/String;)V", (void*)td_on_tts_done},
      {"nativeOnTtsError", "(JLjava/lang/String;)V",
       (void*)td_on_tts_error},
      // D-INT-104：话语被停止（onStop；见 td_on_tts_stop）。
      {"nativeOnTtsStop", "(JLjava/lang/String;Z)V",
       (void*)td_on_tts_stop},
      // 第 4 阶段 C13：任务事件通用转发（TieDirectTtsProgressListener 份）。
      {"nativeOnTaskEvent", "(JIJ)V", (void*)td_on_task_event},
  };
  static const TdJNINativeMethod kOverlayNatives[] = {
      {"nativeOnOverlayTouch",
       "(JLandroid/view/View;Landroid/view/MotionEvent;)Z",
       (void*)td_on_overlay_touch},
  };
  td_register_template_natives(env, activity_class,
                               ".TieDirectWebViewClient",
                               kWebViewClientNatives,
                               sizeof(kWebViewClientNatives) /
                                   sizeof(kWebViewClientNatives[0]));
  td_register_template_natives(env, activity_class,
                               ".TieDirectWebChromeClient",
                               kWebChromeClientNatives,
                               sizeof(kWebChromeClientNatives) /
                                   sizeof(kWebChromeClientNatives[0]));
  td_register_template_natives(env, activity_class,
                               ".TieDirectTtsInitListener", kTtsInitNatives,
                               sizeof(kTtsInitNatives) /
                                   sizeof(kTtsInitNatives[0]));
  td_register_template_natives(env, activity_class,
                               ".TieDirectTtsProgressListener",
                               kTtsProgressNatives,
                               sizeof(kTtsProgressNatives) /
                                   sizeof(kTtsProgressNatives[0]));
  td_register_template_natives(env, activity_class,
                               ".TieDirectOverlayListener", kOverlayNatives,
                               sizeof(kOverlayNatives) /
                                   sizeof(kOverlayNatives[0]));
  td_jni_delete_local_ref(env, activity_class);
  g_td_carrier_natives_registered = 1;
}

// Forward: the destroy hook (D-INT-47), defined next to
// td_register_receiver; td_input_init wires it into the callbacks.
static void td_on_destroy(void* activity_obj);
#ifdef __ANDROID__
static void td_on_destroy_android(ANativeActivity* activity);
#else
static void td_on_destroy_host(void* activity);
#endif

void td_input_init(void* activity) {
  if (activity == NULL) return;
  ANativeActivity* act = (ANativeActivity*)activity;
  g_td_activity = act;
  // 第 4 阶段 C6：ANativeActivity_onCreate 跑在主线程上（S4-C3 (b1)：
  // 主线程即 UI 线程），记下它作任务归属的 UI 线程身份。
  td_task_record_ui_thread();
  // D-INT-64: a second activity instance in the same process (relaunch
  // after BACK, or a new instance on top of a live one) must start
  // with a clean per-instance finish guard. The guard is process
  // global: the first instance's BACK set it to 1, and without a
  // reset the new instance's BACK DOWN is consumed but never calls
  // ANativeActivity_finish — the app will not exit and the user sees
  // an ANR (V19 second-entry log: two BACK UPs, no finish, no
  // onDestroy). The JNI cache / native registration guards below stay
  // process-scoped (per-VM / per-class, still valid); only the
  // per-instance finish guard resets here.
  g_td_finished = 0;
  // D-INT-41: take the JavaVM from the activity struct and fill the
  // JNI cache now. NativeActivity loads the .so with
  // android_dlopen_ext (class-loader namespace), never via
  // System.loadLibrary, so the VM never calls JNI_OnLoad and
  // g_td_java_vm stayed NULL: every JNI builtin then failed silently
  // (td_jni_env() == NULL -> early return, no log), which is why the
  // permission dialog never appeared and logcat showed zero
  // TieDirect lines. This runs on the main thread, before __td_init
  // and the 创建完毕 handler, so every JNI call the handler makes has
  // a live env. Idempotent: the cache fill is guarded by
  // g_td_jni_cache_ready, and a later JNI_OnLoad (if the .so is ever
  // loaded via System.loadLibrary) saves the same VM again.
  if (act->vm != NULL) {
    g_td_java_vm = act->vm;
    td_log(0, "jni vm captured");
    td_jni_init_cache();
    // D-INT-45: register the carrier natives explicitly (RegisterNatives
    // with direct C function pointers). Static registration is invisible
    // on device (android_dlopen_ext load path, no System.loadLibrary),
    // so without this the permission/activity-result/broadcast callbacks
    // die in UnsatisfiedLinkError the moment the carrier calls them.
    td_register_carrier_natives();
    // 第 3 段 W6：JS 接口方法表（后端发射的 __td_js_methods）：每类
    // 一个 td_register_natives_for_class 调用。无 JS 方法的应用不
    // 发射表，td_register_js_methods 直接返回。
    td_register_js_methods();
  } else {
    td_log(1, "jni vm missing: ANativeActivity->vm is NULL");
  }
#ifdef __ANDROID__
  // 第 2 件：尽早开测试日志文件（act->clazz 即 NativeActivity 的
  // Context；拿不到 filesDir 时静默只走 logcat）。
  if (act->clazz != NULL) {
    void* ienv = td_jni_env();
    if (ienv != NULL) td_log_file_init_from_context(ienv, act->clazz);
  }
#endif
  if (act->callbacks == NULL) return;
  // The backend wrapper assigns the same pair in emitted code; this
  // re-assignment is idempotent and keeps the runtime correct when
  // the activity is set up without going through the wrapper.
#ifdef __ANDROID__
  act->callbacks->onInputQueueCreated = td_on_input_queue_created_android;
  act->callbacks->onInputQueueDestroyed =
      td_on_input_queue_destroyed_android;
  // D-INT-69: take the native window (the runtime never wired
  // these: the window stayed DRAW_PENDING and the starting window
  // never dismissed). D-INT-75: the first frame is no longer drawn
  // (see the window-lifecycle comment above).
  act->callbacks->onNativeWindowCreated =
      td_on_native_window_created_android;
  act->callbacks->onNativeWindowDestroyed =
      td_on_native_window_destroyed_android;
  act->callbacks->onNativeWindowRedrawNeeded =
      td_on_native_window_redraw_needed_android;
  // D-INT-47: the destroy hook unregisters the broadcast receiver
  // (V6 back-key exit leaked it: IntentReceiverLeaked ERROR on every
  // exit, 16th device log). The framework calls onDestroy after
  // ANativeActivity_finish; without this the system force-unregisters
  // the receiver at destroy and reports the leak.
  act->callbacks->onDestroy = td_on_destroy_android;
#else
  act->callbacks->onInputQueueCreated = td_on_input_queue_created;
  act->callbacks->onInputQueueDestroyed = td_on_input_queue_destroyed;
  // D-INT-69: native window lifecycle (see above).
  act->callbacks->onNativeWindowCreated = td_on_native_window_created;
  act->callbacks->onNativeWindowDestroyed = td_on_native_window_destroyed;
  act->callbacks->onNativeWindowRedrawNeeded =
      td_on_native_window_redraw_needed;
  act->callbacks->onDestroy = td_on_destroy_host;
#endif
}

// D-75 H1 (S4-D75-5 (a)): build the UI-thread Handler once, in
// td_activity_init (UI thread, JNIEnv* in hand):
//   Looper.getMainLooper() -> new Handler(looper) -> global ref.
// Class + method ids come from the td_jni_init_cache slots
// (Handler.<init>/post, Looper.getMainLooper — the looper slot is
// filled via GetStaticMethodID, D-INT-46). Failure at any step (NULL
// slot, NULL return, pending exception) degrades, never panics: one
// error log, handler stays NULL, init still succeeds — the app keeps
// working on the pre-existing drain points (design §6.5). The cache
// slots' panic policy covers slot filling only; this is runtime
// object creation, not slot filling. The Handler is looper-bound,
// not instance-bound, so an already-built handler is reused across
// activity instances (a failed build retries on the next init, since
// the guard only skips when non-NULL).
static void td_ui_handler_create(void* env) {
  if (g_td_ui_handler != NULL) return;
  void* looper_class =
      td_jni_cached_class(TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER);
  void* get_main_looper =
      td_jni_cached_method(TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER);
  void* handler_class = td_jni_cached_class(TD_JNI_CACHE_HANDLER_INIT);
  void* handler_init = td_jni_cached_method(TD_JNI_CACHE_HANDLER_INIT);
  if (looper_class == NULL || get_main_looper == NULL ||
      handler_class == NULL || handler_init == NULL) {
    td_log(1, "ui handler unavailable: JNI cache slot empty");
    return;
  }
  // td_jni_failed (not a `ret == NULL || check_exception` chain):
  // the exception is always checked even when the value is NULL —
  // the short-circuit form would leave a pending exception behind and
  // poison the NEXT creation attempt (a failed getMainLooper would
  // make the retry fail too). Design §6.5: degrade, never panic.
  void* looper = td_jni_call_static_object_method(env, looper_class,
                                                  get_main_looper);
  if (td_jni_failed(env, looper, "Looper.getMainLooper")) {
    td_log(1, "ui handler unavailable: getMainLooper failed");
    return;
  }
  void* handler_local =
      td_jni_new_object1(env, handler_class, handler_init, looper);
  td_jni_delete_local_ref(env, looper);
  if (td_jni_failed(env, handler_local, "new Handler(looper)")) {
    td_log(1, "ui handler unavailable: new Handler failed");
    return;
  }
  void* handler_global = td_jni_new_global_ref(env, handler_local);
  td_jni_delete_local_ref(env, handler_local);
  if (td_jni_failed(env, handler_global, "NewGlobalRef Handler")) {
    td_log(1, "ui handler unavailable: NewGlobalRef failed");
    return;
  }
  // D-75 H2: the store holds g_td_sched_lock, pairing with
  // td_task_ui_wake's locked snapshot (design §6.3).
  pthread_mutex_lock(&g_td_sched_lock);
  g_td_ui_handler = handler_global;
  pthread_mutex_unlock(&g_td_sched_lock);
  td_log(0, "ui handler created");
}

// D-INT-80: Activity-carrier entry (runtime half of
// nativeOnActivityCreate). System.loadLibrary runs JNI_OnLoad
// (saving g_td_java_vm) before any native method can be called,
// so the VM is already saved here; if it is not, there is no way
// to recover a JavaVM* from a JNIEnv* alone — fail-closed. The
// per-instance state reset mirrors td_input_init (D-INT-64): a
// second activity instance in the same process must start with a
// clean BACK guard and the new instance as the activity object.
// No input-queue or native-window callbacks are installed: the
// Activity path has no AInputQueue and no native window.
int32_t td_activity_init(void* env, void* activity) {
  if (env == NULL || activity == NULL) {
    td_log(1, "activity init: NULL env or activity");
    return 0;
  }
#ifdef __ANDROID__
  // 第 2 件：尽早开测试日志文件（拿不到 filesDir 时静默只走 logcat）。
  td_log_file_init_from_context(env, activity);
#endif
  if (g_td_java_vm == NULL) {
    td_log(1, "activity init: no JavaVM (JNI_OnLoad never ran)");
    return 0;
  }
  g_td_finished = 0;
  // D-75 H2: build the new global ref first, then swap under
  // g_td_sched_lock (design §6.3) so td_task_ui_wake's snapshot never
  // sees a half-swapped ref; the JNI calls stay outside the lock (no
  // JNI under a runtime lock). On failure the old ref stays put.
  void* new_activity_ref = td_jni_new_global_ref(env, activity);
  if (new_activity_ref == NULL) {
    td_log(1, "activity init: NewGlobalRef failed");
    return 0;
  }
  pthread_mutex_lock(&g_td_sched_lock);
  void* old_activity_ref = g_td_activity_jobject;
  g_td_activity_jobject = new_activity_ref;
  pthread_mutex_unlock(&g_td_sched_lock);
  if (old_activity_ref != NULL)
    td_jni_delete_global_ref(env, old_activity_ref);
  // JNI cache (idempotent) + carrier natives (once-guarded) + JS
  // methods (once-guarded). Same three calls td_input_init makes
  // after capturing the VM (D-INT-41/45, W6).
  td_jni_init_cache();
  td_register_carrier_natives();
  td_register_js_methods();
  // 第 4 阶段 C6：nativeOnActivityCreate 跑在主线程上（S4-C3 (b1)），
  // 记下它作任务归属的 UI 线程身份（与 td_input_init 同款）。
  td_task_record_ui_thread();
  // D-75 H1: build the UI Handler on the same (UI) thread, right
  // after the UI-thread identity is recorded. Creation failure only
  // degrades (handler stays NULL); init still succeeds.
  td_ui_handler_create(env);
  td_log(0, "activity init ok");
  return 1;
}

void td_on_input_queue_created(void* activity, void* queue) {
  (void)activity;
  if (queue == NULL) return;
  g_td_input_queue = (AInputQueue*)queue;
  if (!td_input_fns_available()) return;
  ALooper* looper = ALooper_forThread();
  if (looper == NULL) looper = ALooper_prepare(1);
  if (looper == NULL) return;
  g_td_looper = looper;
  AInputQueue_attachLooper((AInputQueue*)queue, looper, 1, td_on_input,
                           NULL);
  // 第 4 阶段 C6：输入泵的 looper 也是 UI 恢复队列的 looper（S4-C15
  // (a)：恢复队列挂同一 looper，不另起泵线程）。队列销毁时不摘 eventfd
  // （looper 随线程存活，输入队列重建仍用同一 looper）。
  td_task_ui_attach_looper(looper);
}

void td_on_input_queue_destroyed(void* activity, void* queue) {
  (void)activity;
  if (queue == NULL) return;
  if (g_td_input_queue == (AInputQueue*)queue) g_td_input_queue = NULL;
  g_td_looper = NULL;
  if (!td_input_fns_available()) return;
  AInputQueue_detachLooper((AInputQueue*)queue);
}

int32_t td_on_input(int32_t fd, int32_t events, void* data) {
  (void)fd;
  (void)events;
  (void)data;
  AInputQueue* queue = g_td_input_queue;
  if (queue == NULL || !td_input_fns_available()) return 1;
  AInputEvent* ev = NULL;
  while (AInputQueue_getEvent(queue, &ev) >= 0) {
    // D-INT-62: ev == NULL 时必须 break，不能 continue。getEvent
    // 返回 >= 0 即称有事件；若它给出 NULL（契约外，但个别实现或
    // 竞态下可能），continue 不消耗任何事件、只等 getEvent 变负
    // 值——一旦该分支被触发即原地死循环，主线程空转、按键 8 秒无
    // 响应（V19 ANR 症状）。break 后 looper 下次有输入再调本函数，
    // 不丢事件；warn 日志让真机可查该分支是否触发过。
    if (ev == NULL) {
      td_log(1, "input pump: getEvent returned NULL event, stop draining");
      break;
    }
    // D-INT-67 探针：V16 真机上触摸按下（event 7）0 行、连
    // "no handler" 都没有，而按键走同一泵正常；主机已核对订阅
    // （event 7 已注册）、事件号映射、MOTION 分支、队列挂接、
    // 清单均无误。motion 只能在两处静默丢：(a) 根本没进队列
    // （窗口/分发层问题），(b) preDispatch 消费（continue 不打
    // log、不 finish）。这两条 log 区分二者：下次真机 log 里
    // 若无 "motion event action=" 即 (a)，若有 action 但随后
    // "consumed by preDispatch" 即 (b)。只打 motion，key 已有
    // 自己的分发 log。
    int32_t ev_type = AInputEvent_getType(ev);
    if (ev_type == 2 /* AINPUT_EVENT_TYPE_MOTION */) {
      td_log(0, "input pump: motion event action=%d",
             (int)(AMotionEvent_getAction(ev) & 0xff));
    }
    // Pre-dispatched by the framework (e.g. IME): already consumed,
    // do not finish it again (native_app_glue shape).
    if (AInputQueue_preDispatchEvent(queue, ev) != 0) {
      if (ev_type == 2 /* AINPUT_EVENT_TYPE_MOTION */) {
        td_log(0, "input pump: motion event consumed by preDispatch");
      }
      continue;
    }
    int32_t handled = 0;
    if (ev_type == 1 /* AINPUT_EVENT_TYPE_KEY */) {
      int32_t action = AKeyEvent_getAction(ev);
      int32_t code = AKeyEvent_getKeyCode(ev);
      if (code == 4 /* AKEYCODE_BACK */ && action == 0 /* ACTION_DOWN */) {
        if (g_td_finished == 0) {
          g_td_finished = 1;
          if (g_td_activity != NULL) {
            ANativeActivity_finish(g_td_activity);
          }
        }
        handled = 1;
      } else if (action == 0 /* ACTION_DOWN */ ||
                 action == 1 /* ACTION_UP */) {
        // 第 3 段 W6：按键分发（§7.1）。事件号按 活动.t 声明顺序
        // 硬编码（TD_EVENT_KEY_DOWN/UP，见 td_runtime.h）；handle
        // 是窗口句柄（g_td_activity_handle，未创建窗口时为 NULL，
        // td_event_fire 直接返回 0）。handled 取处理块返回值
        // （真 = 消费；无订阅时 td_event_fire 返回 0）。
        int32_t event_no = (action == 0) ? TD_EVENT_KEY_DOWN
                                         : TD_EVENT_KEY_UP;
        TdArray* pack = td_make_pack(1);
        int64_t* slots = (int64_t*)pack->elems;
        slots[0] = code;
        if (td_event_fire(g_td_activity_handle, event_no, pack) != 0)
          handled = 1;
      }
      // Other key actions (e.g. ACTION_MULTIPLE): not consumed.
    } else if (ev_type == 2 /* AINPUT_EVENT_TYPE_MOTION */) {
      // 第 3 段 W6：触摸分发（§7.1，P3-7 (b) 点按形态：DOWN/MOVE/
      // UP；手势不做）。动作取低字节（高字节是指针索引）；坐标经
      // NDK 直读 float 后截断为整数（事件包只传 int64 槽）。
      int32_t action = AMotionEvent_getAction(ev) & 0xff;
      int32_t event_no = 0;
      if (action == 0 /* ACTION_DOWN */) event_no = TD_EVENT_TOUCH_DOWN;
      else if (action == 2 /* ACTION_MOVE */) event_no = TD_EVENT_TOUCH_MOVE;
      else if (action == 1 /* ACTION_UP */) event_no = TD_EVENT_TOUCH_UP;
      if (event_no != 0) {
        TdArray* pack = td_make_pack(2);
        int64_t* slots = (int64_t*)pack->elems;
        slots[0] = (int64_t)AMotionEvent_getX(ev, 0);
        slots[1] = (int64_t)AMotionEvent_getY(ev, 0);
        if (td_event_fire(g_td_activity_handle, event_no, pack) != 0)
          handled = 1;
      }
    }
    // Other event types: not consumed (S2-N24).
    AInputQueue_finishEvent(queue, ev, handled);
  }
  return 1;
}

void td_set_activity_handle(void* handle) {
  g_td_activity_handle = handle;
  // D-INT-80: the activity object is td_activity_jobject() in both
  // paths (native: g_td_activity->clazz; Activity: the stored
  // global ref). The old g_td_activity == NULL check would skip
  // the write entirely on the Activity path.
  void* activity_obj = td_activity_jobject();
  if (handle == NULL || activity_obj == NULL) return;
  // Best-effort mNativeHandle write (stage-2 §2.3, main path): the
  // carrier class is resolved from the activity instance itself
  // (GetObjectClass), so no app package is needed. Any failure leaves
  // the global handle as the fallback; forwarders fall back to it.
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "activity handle: no JNIEnv, mNativeHandle not written");
    return;
  }
  void* cls = td_jni_get_object_class(env, activity_obj);
  if (td_jni_failed(env, cls, "GetObjectClass (activity)")) return;
  void* fid = td_jni_get_field_id(env, cls, "mNativeHandle", "J");
  if (td_jni_failed(env, fid, "GetFieldID mNativeHandle")) {
    td_jni_delete_local_ref(env, cls);
    return;
  }
  td_jni_set_long_field(env, activity_obj, fid, (int64_t)handle);
  if (td_jni_check_exception_logged(env, "SetLongField mNativeHandle")) {
    td_log(1, "mNativeHandle write failed");
  } else {
    td_log(0, "activity handle set");
  }
  td_jni_delete_local_ref(env, cls);
}

void* td_activity_handle(void) { return g_td_activity_handle; }

// ---------------------------------------------------------------------------
// Pending-callback tables (stage-2 §3.2/§3.5).
// ---------------------------------------------------------------------------

typedef struct {
  int32_t in_use;
  int32_t kind;
  int32_t code;
  void* handle;
  int32_t event_no;
} TdRequestEntry;

static TdRequestEntry g_td_requests[TD_REQUEST_MAX];

int td_request_register(int32_t kind, int32_t code, void* handle,
                        int32_t event_no) {
  if (handle == NULL) return 0;
  for (int i = 0; i < TD_REQUEST_MAX; ++i) {
    if (g_td_requests[i].in_use && g_td_requests[i].kind == kind &&
        g_td_requests[i].code == code) {
      g_td_requests[i].handle = handle;
      g_td_requests[i].event_no = event_no;
      return 1;
    }
  }
  for (int i = 0; i < TD_REQUEST_MAX; ++i) {
    if (!g_td_requests[i].in_use) {
      g_td_requests[i].in_use = 1;
      g_td_requests[i].kind = kind;
      g_td_requests[i].code = code;
      g_td_requests[i].handle = handle;
      g_td_requests[i].event_no = event_no;
      return 1;
    }
  }
  td_log(1, "request table full (kind=%d code=%d)", (int)kind, (int)code);
  return 0;
}

int td_request_lookup(int32_t kind, int32_t code, void** handle_out,
                      int32_t* event_no_out) {
  for (int i = 0; i < TD_REQUEST_MAX; ++i) {
    if (g_td_requests[i].in_use && g_td_requests[i].kind == kind &&
        g_td_requests[i].code == code) {
      if (handle_out != NULL) *handle_out = g_td_requests[i].handle;
      if (event_no_out != NULL) *event_no_out = g_td_requests[i].event_no;
      return 1;
    }
  }
  return 0;
}

void td_request_remove(int32_t kind, int32_t code) {
  for (int i = 0; i < TD_REQUEST_MAX; ++i) {
    if (g_td_requests[i].in_use && g_td_requests[i].kind == kind &&
        g_td_requests[i].code == code) {
      g_td_requests[i].in_use = 0;
      g_td_requests[i].handle = NULL;
      return;
    }
  }
}

typedef struct {
  int32_t in_use;
  void* handle;
  int32_t event_no;
  char* action;  // owned copy (NULL = empty action)
} TdReceiverEntry;

// 第 3 段 W6：多动作接收器表（§7.3）。ONE receiver instance serves
// many actions: each action has its own (handle, event_no) entry;
// the instance + IntentFilter are shared (g_td_receiver_obj /
// g_td_receiver_filter_obj, global refs held for the activity's life,
// C-8). A duplicate action returns 0 (S2-N20, now per-action).
static TdReceiverEntry g_td_receivers[TD_RECEIVER_MAX_ACTIONS];
// Global ref to the TieDirectReceiver instance, held for the life of
// the activity so the system cannot GC it. Released in
// td_unregister_receiver (D-INT-47) when the activity is destroyed;
// until then the receiver must stay alive, or a broadcast arriving
// while the app runs would fire into a collected object.
static void* g_td_receiver_obj = NULL;
// D-INT-64: the activity instance whose Context registered the
// receiver (the ANativeActivity* at registration time). The system
// registration belongs to that Context: unregistering it from a
// different activity instance's Context throws
// IllegalArgumentException ("Receiver not registered"). A second
// entry in the same process must not unregister the first
// instance's receiver when the second instance is destroyed; the
// owner unregisters on its own destroy.
static void* g_td_receiver_owner = NULL;
// Global ref to the live IntentFilter (all registered actions). The
// system copies the filter at registerReceiver time, so every
// add/remove rebuilds this filter and re-registers the same instance
// (the system replaces the filter on re-registration).
static void* g_td_receiver_filter_obj = NULL;

int td_receiver_register(void* handle, int32_t event_no,
                         const char* action) {
  if (handle == NULL) return 0;
  const char* key = action != NULL ? action : "";
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    if (g_td_receivers[i].in_use && g_td_receivers[i].action != NULL &&
        strcmp(g_td_receivers[i].action, key) == 0) {
      td_log(1, "broadcast receiver already registered for action %s",
             key);
      return 0;
    }
  }
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    if (g_td_receivers[i].in_use) continue;
    char* copy = NULL;
    size_t len = strlen(key);
    copy = (char*)td_alloc((int64_t)len + 1);
    if (copy == NULL) td_panic_alloc(0, 0);
    memcpy(copy, key, len + 1);
    g_td_receivers[i].in_use = 1;
    g_td_receivers[i].handle = handle;
    g_td_receivers[i].event_no = event_no;
    g_td_receivers[i].action = copy;
    return 1;
  }
  td_log(1, "broadcast receiver action table full (%d)",
         TD_RECEIVER_MAX_ACTIONS);
  return 0;
}

int td_receiver_lookup(const char* action, void** handle_out,
                       int32_t* event_no_out) {
  const char* key = action != NULL ? action : "";
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    if (!g_td_receivers[i].in_use) continue;
    if (g_td_receivers[i].action == NULL ||
        strcmp(g_td_receivers[i].action, key) == 0) {
      if (handle_out != NULL) *handle_out = g_td_receivers[i].handle;
      if (event_no_out != NULL)
        *event_no_out = g_td_receivers[i].event_no;
      return 1;
    }
  }
  return 0;
}

int td_receiver_action_count(void) {
  int n = 0;
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i)
    if (g_td_receivers[i].in_use) ++n;
  return n;
}

// Drop one table entry by action (frees its owned copy). Returns 1
// when an entry was dropped, 0 when the action was not registered.
static int td_receiver_remove_action(const char* action) {
  const char* key = action != NULL ? action : "";
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    if (!g_td_receivers[i].in_use) continue;
    if (g_td_receivers[i].action == NULL ||
        strcmp(g_td_receivers[i].action, key) == 0) {
      g_td_receivers[i].in_use = 0;
      g_td_receivers[i].handle = NULL;
      if (g_td_receivers[i].action != NULL) {
        free(g_td_receivers[i].action);
        g_td_receivers[i].action = NULL;
      }
      return 1;
    }
  }
  return 0;
}

// ---------------------------------------------------------------------------
// Java->native forwarders (stage-2 §2.3/§3.3). The backend emits the
// Java_* symbols as one-instruction branches to these helpers; all
// conversion lives here. Conversion failures fall back to
// refused/empty and still fire the event (design §3.3); an unknown
// request code (or no receiver) is logged and dropped.
// ---------------------------------------------------------------------------

static TdArray* td_make_pack(int64_t count) {
  TdArray* pack = td_array_new(8, count);
  if (pack == NULL) td_panic_alloc(0, 0);
  return pack;
}

void td_on_permission_result(void* env, void* clazz, int64_t handle,
                             int32_t request_code, void* permissions,
                             void* grant_results) {
  (void)clazz;
  (void)handle;
  if (env == NULL) return;
  void* fire_handle = NULL;
  int32_t event_no = 0;
  if (!td_request_lookup(TD_REQUEST_PERMISSION, request_code, &fire_handle,
                         &event_no)) {
    td_log(1, "permission result: unknown request code %d",
           (int)request_code);
    return;
  }
  td_request_remove(TD_REQUEST_PERMISSION, request_code);
  void* perm_jstr = NULL;
  char* perm = NULL;
  int64_t perm_len = 0;
  if (permissions != NULL &&
      td_jni_get_array_length(env, permissions) >= 1) {
    perm_jstr = td_jni_get_object_array_element(env, permissions, 0);
    if (perm_jstr != NULL) {
      perm = td_jni_copy_string(env, perm_jstr, &perm_len);
    }
  }
  if (td_jni_check_exception(env)) {
    perm = NULL;
    perm_len = 0;
  }
  int granted = 0;
  if (grant_results != NULL &&
      td_jni_get_array_length(env, grant_results) >= 1) {
    int32_t* elems = td_jni_get_int_array_elements(env, grant_results);
    if (elems != NULL) {
      granted = (elems[0] == 0);  // PERMISSION_GRANTED == 0
      td_jni_release_int_array_elements(env, grant_results, elems,
                                        TD_JNI_ABORT);
    }
  }
  if (td_jni_check_exception(env)) granted = 0;
  int permanent = 0;
  if (!granted && perm_jstr != NULL) {
    // Permanent denial = denied and shouldShowRequestPermission-
    // Rationale == false (S2-N17). The rationale call needs the
    // Activity instance (td_activity_jobject() in both paths,
    // D-INT-83: the old g_td_activity check left the Activity
    // carrier with no instance here, so permanent denial was never
    // detected); without it the answer is unknowable and permanent
    // stays false.
    void* mid =
        td_jni_cached_method(TD_JNI_CACHE_SHOULD_SHOW_RATIONALE);
    void* activity = td_activity_jobject();
    if (mid != NULL && activity != NULL) {
      unsigned char show =
          td_jni_call_boolean_method(env, activity, mid, perm_jstr);
      if (!td_jni_check_exception(env)) permanent = (show == 0);
    }
  }
  TdString* perm_text =
      td_string_from_cstr(perm != NULL ? perm : "", perm_len);
  TdArray* pack = td_make_pack(3);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)perm_text;
  slots[1] = granted ? 1 : 0;
  slots[2] = permanent ? 1 : 0;
  td_log(0, "permission result %s granted=%s permanent=%s",
         perm != NULL ? perm : "", granted ? "真" : "假",
         permanent ? "真" : "假");
  td_event_fire(fire_handle, event_no, pack);
  // 第 4 阶段 C9：同一回调既触发事件块又恢复任务（设计稿 §9.3）——
  // 事件先行（既有行为不变），再按请求码分发给挂起的权限任务（无
  // 登记者时丢弃并打日志）。分发内的 UI 排空见
  // td_task_dispatch_permission_result（D-70）。
  td_task_dispatch_permission_result(request_code, granted, permanent);
  if (perm != NULL) free(perm);
  if (perm_jstr != NULL) td_jni_delete_local_ref(env, perm_jstr);
}

void td_on_activity_result(void* env, void* clazz, int64_t handle,
                           int32_t request_code, int32_t result_code,
                           void* data) {
  (void)clazz;
  (void)handle;
  if (env == NULL) return;
  void* fire_handle = NULL;
  int32_t event_no = 0;
  if (!td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, request_code,
                         &fire_handle, &event_no)) {
    td_log(1, "activity result: unknown request code %d",
           (int)request_code);
    return;
  }
  td_request_remove(TD_REQUEST_ACTIVITY_RESULT, request_code);
  TdString* data_text = NULL;
  if (data != NULL) {
    void* get_data = td_jni_cached_method(TD_JNI_CACHE_INTENT_GET_DATA);
    void* uri = NULL;
    if (get_data != NULL) {
      uri = td_jni_call_object_method(env, data, get_data);
    }
    if (!td_jni_check_exception(env) && uri != NULL) {
      void* to_string = td_jni_cached_method(TD_JNI_CACHE_URI_TO_STRING);
      void* str = NULL;
      if (to_string != NULL) {
        str = td_jni_call_object_method(env, uri, to_string);
      }
      if (!td_jni_check_exception(env) && str != NULL) {
        int64_t len = 0;
        char* bytes = td_jni_copy_string(env, str, &len);
        if (bytes != NULL) {
          data_text = td_string_from_cstr(bytes, len);
          free(bytes);
        }
        td_jni_delete_local_ref(env, str);
      }
      td_jni_delete_local_ref(env, uri);
    }
  }
  TdArray* pack = td_make_pack(4);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = request_code;
  slots[1] = result_code;
  slots[2] = (int64_t)(intptr_t)data_text;
  // 第 3 段 W6 Extras：Intent 对象原样进末槽（事件的 意图 参数）；
  // 无 Intent 时为 NULL，处理块里须判空。jobject 只在本次 JNI 帧内
  // 有效：处理块若须跨帧持有，须自己 NewGlobalRef（绑定调用内取
  // extras 是同帧操作，无此问题）。
  slots[3] = (int64_t)(intptr_t)data;
  td_log(0, "activity result code=%d result=%d data=%s",
         (int)request_code, (int)result_code,
         data_text != NULL ? data_text->data : "");
  td_event_fire(fire_handle, event_no, pack);
}

void td_on_broadcast(void* env, void* clazz, int64_t handle, void* action,
                     void* intent) {
  (void)clazz;
  (void)handle;
  if (env == NULL) return;
  TdString* action_text = NULL;
  if (action != NULL) {
    int64_t len = 0;
    char* bytes = td_jni_copy_string(env, action, &len);
    if (bytes != NULL) {
      action_text = td_string_from_cstr(bytes, len);
      free(bytes);
    }
  }
  td_jni_check_exception(env);
  // 第 3 段 W6：多动作分发——按 action 查表（同一实例多动作），
  // 找不到的动作记 warn 丢弃（系统侧仍注册着该动作，见
  // td_unregister_receiver_action 的失败路径）。
  void* fire_handle = NULL;
  int32_t event_no = 0;
  if (!td_receiver_lookup(action_text != NULL ? action_text->data : NULL,
                          &fire_handle, &event_no)) {
    td_log(1, "broadcast received with no receiver for action %s",
           action_text != NULL ? action_text->data : "");
    return;
  }
  // D-INT-106：接收器表是进程级的，二次进入（同进程新 activity
  // 实例）时旧条目仍指第一实例的句柄——2026-12-07 16:25:26 真机
  // log：同 pid 第二次 init 打 "broadcast receiver already
  // registered"，handle 已换。表只提供事件号，句柄取当前活动
  // （W10 td_forwarder_handle 同款回退），分发才走到当前实例的
  // 事件块与桥等待者表；无当前活动时（host 测试、init 前广播）
  // 仍用表里句柄，行为不变。注意表不改指：第一实例回到前台时，
  // 销毁第二实例会清空当前句柄（见 td_on_destroy），回退正好指
  // 回第一实例。Java 侧接收器对象的 mNativeHandle 同样是旧的
  // （创建时写死），但本函数本就忽略传入句柄，无影响。
  if (g_td_activity_handle != NULL) fire_handle = g_td_activity_handle;
  TdArray* pack = td_make_pack(2);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)action_text;
  // 第 3 段 W6 Extras：Intent 对象原样进末槽（事件的 意图 参数），
  // 与 td_on_activity_result 同款帧内有效约定。
  slots[1] = (int64_t)(intptr_t)intent;
  td_log(0, "broadcast received %s",
         action_text != NULL ? action_text->data : "");
  td_event_fire(fire_handle, event_no, pack);
}

// Stage-3 W6 forwarder helpers: jstring -> TdString* (NULL on NULL
// input or conversion failure; the caller fires with an empty/NULL
// text, never drops the event for a bad string).
static TdString* td_text_from_jstr(void* env, void* jstr) {
  if (jstr == NULL) return NULL;
  int64_t len = 0;
  char* bytes = td_jni_copy_string(env, jstr, &len);
  if (bytes == NULL) return NULL;
  TdString* text = td_string_from_cstr(bytes, len);
  free(bytes);
  return text;
}

// WebView.getUrl() by lazy resolution (W6: onProgressChanged carries
// no URL, so the forwarder reads the WebView's current URL; failure
// -> NULL, the event fires with an empty 网址, never dropped).
static TdString* td_webview_url(void* env, void* webview) {
  if (webview == NULL) return NULL;
  void* cls = td_jni_get_object_class(env, webview);
  if (td_jni_failed(env, cls, "GetObjectClass (WebView)")) return NULL;
  void* mid = td_jni_get_method_id(env, cls, "getUrl",
                                   "()Ljava/lang/String;");
  if (td_jni_failed(env, mid, "GetMethodID WebView.getUrl")) {
    td_jni_delete_local_ref(env, cls);
    return NULL;
  }
  void* url = td_jni_call_object_method(env, webview, mid);
  TdString* text = NULL;
  if (!td_jni_check_exception(env) && url != NULL) {
    text = td_text_from_jstr(env, url);
    td_jni_delete_local_ref(env, url);
  }
  td_jni_delete_local_ref(env, cls);
  return text;
}

// Stage-3 W5 forwarders (design §4.2/§4.3; see td_runtime.h). W6
// bodies dispatch the matching 活动 event (event numbers TD_EVENT_*
// in td_runtime.h); unsubscribed events are dropped by td_event_fire
// (warn, return 0). Boolean forwarders return the handler's answer;
// with no handler they return 0 (false): the safe default -- do not
// consume the touch, do not override the URL, do not dismiss the JS
// dialog. JS-interface forwarders run on the WebView JS thread, not
// the main thread, so their bodies must never touch UI directly
// (design §4.3).
//
// 第 3 段 W10：模板载体转发器的句柄回退。用户代码 `new` 出的载体实例
// （`new <包>.TieDirectWebViewClient()`）走无参 `<init>()V`，
// mNativeHandle 恒为 0——模板 `<init>` 从不写该字段（只有
// Activity/Receiver 由运行时写，见 td_set_activity_handle 与
// td_register_receiver）；转发器收到的 handle 因而为 0。单 Activity
// 应用里事件只属于当前活动，故 0 句柄回退到全局活动句柄
// g_td_activity_handle（td_set_activity_handle 的注释早写了
// “forwarders fall back to it”，W5/W6 的转发器却一直没做）。
// 无活动时回退仍为 NULL，td_event_fire 照旧丢弃（与旧行为一致）。
// (design §4.3).
static void* td_forwarder_handle(int64_t handle) {
  if (handle != 0) return (void*)(intptr_t)handle;
  return g_td_activity_handle;
}

void td_on_page_finished(void* env, void* clazz, int64_t handle,
                         void* webview, void* url) {
  (void)clazz;
  (void)webview;
  if (env == NULL) return;
  TdString* url_text = td_text_from_jstr(env, url);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)url_text;
  td_log(0, "webview page finished %s",
         url_text != NULL ? url_text->data : "");
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_PAGE_FINISHED, pack);
}

void td_on_received_error(void* env, void* clazz, int64_t handle,
                          void* webview, int32_t error_code, void* description,
                          void* failing_url) {
  (void)clazz;
  (void)webview;
  if (env == NULL) return;
  TdString* url_text = td_text_from_jstr(env, failing_url);
  TdString* desc_text = td_text_from_jstr(env, description);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(3);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)url_text;
  slots[1] = error_code;
  slots[2] = (int64_t)(intptr_t)desc_text;
  td_log(0, "webview received error %d %s", (int)error_code,
         url_text != NULL ? url_text->data : "");
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_PAGE_ERROR, pack);
}

unsigned char td_on_should_override_url_loading(void* env, void* clazz,
                                                int64_t handle, void* webview,
                                                void* url) {
  (void)clazz;
  (void)handle;
  (void)webview;
  (void)url;
  if (env == NULL) return 0;
  // No event for this callback (design §4.2): only forward, never
  // intercept -- always false, the WebView loads the URL itself.
  td_log(0, "webview should override url loading: false (no event)");
  return 0;
}

void td_on_progress_changed(void* env, void* clazz, int64_t handle,
                            void* webview, int32_t progress) {
  (void)clazz;
  if (env == NULL) return;
  // onProgressChanged carries no URL: read the WebView's current URL
  // (lazy getUrl; NULL on failure, the event still fires).
  TdString* url_text = td_webview_url(env, webview);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(2);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)url_text;
  slots[1] = progress;
  td_log(0, "webview progress %d %s", (int)progress,
         url_text != NULL ? url_text->data : "");
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_PAGE_PROGRESS, pack);
}

// The JsResult confirm step (W6): when the #网页脚本弹窗 handler
// answers true ("handled"), the pending JS call must be released --
// returning true without confirming would leave the page blocked.
// confirm() does not pop a dialog; it just unblocks the JS call with
// the OK outcome (design §4.2's "不替用户弹框" is about not showing a
// dialog, not about leaving the call pending). False -> the WebView
// shows its default dialog, which confirms/cancels by itself.
static void td_js_result_confirm(void* env, void* result) {
  if (result == NULL) return;
  void* cls = td_jni_get_object_class(env, result);
  if (td_jni_failed(env, cls, "GetObjectClass (JsResult)")) return;
  void* mid = td_jni_get_method_id(env, cls, "confirm", "()V");
  if (td_jni_failed(env, mid, "GetMethodID JsResult.confirm")) {
    td_jni_delete_local_ref(env, cls);
    return;
  }
  td_jni_call_void_method0(env, result, mid);
  td_jni_check_exception_logged(env, "JsResult.confirm");
  td_jni_delete_local_ref(env, cls);
}

unsigned char td_on_js_alert(void* env, void* clazz, int64_t handle,
                             void* webview, void* url, void* message,
                             void* result) {
  (void)clazz;
  (void)webview;
  if (env == NULL) return 0;
  TdString* url_text = td_text_from_jstr(env, url);
  TdString* msg_text = td_text_from_jstr(env, message);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(2);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)url_text;
  slots[1] = (int64_t)(intptr_t)msg_text;
  td_log(0, "webview js alert %s", msg_text != NULL ? msg_text->data : "");
  int64_t answer =
      td_event_fire(td_forwarder_handle(handle), TD_EVENT_JS_DIALOG, pack);
  if (answer != 0) td_js_result_confirm(env, result);
  return answer != 0 ? 1 : 0;
}

unsigned char td_on_js_confirm(void* env, void* clazz, int64_t handle,
                               void* webview, void* url, void* message,
                               void* result) {
  (void)clazz;
  (void)webview;
  if (env == NULL) return 0;
  TdString* url_text = td_text_from_jstr(env, url);
  TdString* msg_text = td_text_from_jstr(env, message);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(2);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)url_text;
  slots[1] = (int64_t)(intptr_t)msg_text;
  td_log(0, "webview js confirm %s",
         msg_text != NULL ? msg_text->data : "");
  int64_t answer =
      td_event_fire(td_forwarder_handle(handle), TD_EVENT_JS_DIALOG, pack);
  if (answer != 0) td_js_result_confirm(env, result);
  return answer != 0 ? 1 : 0;
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C10：平台任务形态——TTS（设计稿 §8.3、§9.2；契约见
// DEVIATIONS.md D-72）。就绪状态与朗读序号见 td_runtime.h 的 C10 块。
// ---------------------------------------------------------------------------

// 最近一次 onInit 的状态码（0 = SUCCESS）、是否到达过、是否就绪。
static int32_t g_td_tts_init_status = 0;
static int g_td_tts_init_seen = 0;
static int g_td_tts_ready = 0;
// 朗读序号（登记表句柄）：进程内单调递增，从
// TD_TASK_HANDLE_TTS_BASE 起（D-INT-104：基址与权限请求码段分开，
// 见 td_runtime.h 的 C9 块；0 保留作“非任务话语编号”，解析失败/
// 事件形态编号时回 0，分发跳过）。序号分配由
// g_td_tts_lock 保护（g_td_task_lock 定义在文件后部的任务节，此处
// 不可用；分配与登记是两步——序号唯一即够，不须与登记原子）。
static int64_t g_td_tts_seq = TD_TASK_HANDLE_TTS_BASE;
static pthread_mutex_t g_td_tts_lock = PTHREAD_MUTEX_INITIALIZER;

// 话语编号 → 任务句柄：任务形态的朗读用 "td-tts-<序号>" 作话语编号；
// 事件形态的用户自定编号（如 "u1"）、NULL、非全数字后缀一律回 0
// （只走事件、不分发任务）。前缀是运行时与载体之间的私有约定，
// 用户代码几乎不会撞上；撞上时分发按序号查表，查不到即丢弃（不崩）。
static int64_t td_tts_task_seq_from_id(const TdString* id) {
  static const char kPrefix[] = "td-tts-";
  static const int64_t kPrefixLen = (int64_t)sizeof(kPrefix) - 1;
  if (id == NULL || id->data == NULL) return 0;
  int64_t len = id->len < 0 ? 0 : id->len;
  if (len <= kPrefixLen) return 0;
  if (memcmp(id->data, kPrefix, (size_t)kPrefixLen) != 0) return 0;
  int64_t seq = 0;
  for (int64_t i = kPrefixLen; i < len; ++i) {
    char c = id->data[i];
    if (c < '0' || c > '9') return 0;
    seq = seq * 10 + (c - '0');
    if (seq <= 0) return 0;  // 溢出回绕，非法
  }
  return seq;
}

void td_on_tts_init(void* env, void* clazz, int64_t handle, int32_t status) {
  (void)clazz;
  if (env == NULL) return;
  // 第 4 阶段 C10（D-72）：就绪状态供任务形态的 朗读 查（就绪是前置
  // 条件）：状态 0 = 就绪，非 0 = 未就绪；最近一次 onInit 的状态码
  // 即未就绪时任务立即失败的错误码（onInit 从未到达时无码，见
  // td_tts_speak_task 取通用码 1）。全局量，与事件形态同款假设
  // （单 TTS 实例；多实例时取最近一次 onInit）。
  g_td_tts_init_status = status;
  g_td_tts_init_seen = 1;
  g_td_tts_ready = (status == 0);
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = status;
  td_log(0, "tts init status %d", (int)status);
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_TTS_READY, pack);
}

void td_on_tts_start(void* env, void* clazz, int64_t handle,
                     void* utterance_id) {
  (void)clazz;
  if (env == NULL) return;
  TdString* id_text = td_text_from_jstr(env, utterance_id);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)id_text;
  td_log(0, "tts start %s", id_text != NULL ? id_text->data : "");
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_TTS_START, pack);
}

void td_on_tts_done(void* env, void* clazz, int64_t handle,
                    void* utterance_id) {
  (void)clazz;
  if (env == NULL) return;
  TdString* id_text = td_text_from_jstr(env, utterance_id);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)id_text;
  td_log(0, "tts done %s", id_text != NULL ? id_text->data : "");
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_TTS_DONE, pack);
  // 第 4 阶段 C10：同一回调既触发事件块又恢复任务（设计稿 §9.3）——
  // 事件先行（既有行为不变），再按话语编号分发给挂起的朗读任务（非
  // 任务编号时解析回 0，分发跳过）。分发内的 UI 排空见
  // td_task_dispatch_tts_done（D-70 同款）。
  td_task_dispatch_tts_done(td_tts_task_seq_from_id(id_text));
}

void td_on_tts_error(void* env, void* clazz, int64_t handle,
                     void* utterance_id) {
  (void)clazz;
  if (env == NULL) return;
  TdString* id_text = td_text_from_jstr(env, utterance_id);
  td_jni_check_exception(env);
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)id_text;
  td_log(0, "tts error %s", id_text != NULL ? id_text->data : "");
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_TTS_ERROR, pack);
  // 第 4 阶段 C10：同上，失败分发（onError 不带状态码，任务以通用码
  // 1 失败，见 S4-C2 (b1)）。
  td_task_dispatch_tts_error(td_tts_task_seq_from_id(id_text));
}

// D-INT-104：话语被停止（onStop，(Ljava/lang/String;Z)V；
// interrupted 暂只记日志，不进任务状态）。Android 对已开始播放后
// 被停止/冲掉（QUEUE_FLUSH）的话语只发 onStop、不发 onDone——
// 无此入口时该话语的任务永挂起、登记条目永泄漏（见
// td_task_dispatch_tts_stop）。
// 第 4 阶段 B1-2（S4-B1-N2/N3）：另发 19 号用户事件
// 语音朗读停止(话语编号)——任务分发在先、事件分发在后（任务的
// 失败先落袋，再跑事件块；桥完成在 td_event_fire 内事件块之后，
// 与 td_on_tts_done/error 的“事件与任务共存”同款挂接，只是顺序
// 相反：done/error 是事件先行、任务随后，本处按设计稿 §4.2 取
// 任务分发 → 事件分发）。取消不产生停止事件：取消只置标志、朗读
// 继续到 onDone，本函数只在引擎 onStop 到达时被调；任务已终态或
// 从未建任务时分发丢弃、事件照发（事件与任务独立）。话语编号解析
// 同 td_on_tts_done/error（非任务编号回 0，分发跳过；事件包仍带
// 原编号文本）。
void td_on_tts_stop(void* env, void* clazz, int64_t handle,
                    void* utterance_id, int32_t interrupted) {
  (void)clazz;
  if (env == NULL) return;
  TdString* id_text = td_text_from_jstr(env, utterance_id);
  td_jni_check_exception(env);
  td_log(0, "tts stop %s interrupted=%d",
         id_text != NULL ? id_text->data : "", (int)interrupted);
  td_task_dispatch_tts_stop(td_tts_task_seq_from_id(id_text));
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)(intptr_t)id_text;
  td_event_fire(td_forwarder_handle(handle), TD_EVENT_TTS_STOPPED, pack);
}

// 第 4 阶段 C13：任务事件通用转发（设计稿 §9.1；DEVIATIONS.md D-73）。
// 载体回调在既有 native 转发之后另调 nativeOnTaskEvent(handle,
// event_no, arg)，本函数是其 C 实现（RegisterNatives 注册 + 后端
// Java_* 转发桩，见 td_register_carrier_natives 与 aarch64_backend）。
// 只做两件事：(a) 按 arg（任务登记句柄）查表并恢复仍 pending 的任务；
// (b) 其它一概不管——事件触发与结果分发仍由既有 native 分发器做，
// 结果数据不走本通道，任务完成只在一处发生，不重复。
// 顺序保证：载体先调既有 native、后调本方法，故本方法到达时 C9/C10
// 的任务多半已完成并注销——查不到是预期状态，静默丢弃，不打日志
// （否则每次权限/TTS 回调都多一条丢弃日志）；arg == 0（TTS 侧）同
// 样无句柄可查。未知 event_no 只打日志、不崩溃（fail-closed）。
void td_on_task_event(void* env, void* clazz, int64_t handle,
                      int32_t event_no, int64_t arg) {
  (void)clazz;
  (void)handle;
  if (env == NULL) return;
  if (event_no != TD_EVENT_PERMISSION_RESULT &&
      event_no != TD_EVENT_TTS_READY && event_no != TD_EVENT_TTS_START &&
      event_no != TD_EVENT_TTS_DONE && event_no != TD_EVENT_TTS_ERROR) {
    td_log(1, "task event: unknown event %d", (int)event_no);
    return;
  }
  if (arg == 0) return;  // TTS 侧：无数字句柄，分发已由既有 native 做完
  void* task = td_task_registry_lookup(arg);
  if (task == NULL) return;  // 已完成并注销（预期），静默丢弃
  td_task_resume(task);      // 仍 pending：恢复投递回顾属调度器
}

unsigned char td_on_overlay_touch(void* env, void* clazz, int64_t handle,
                                  void* view, void* event) {
  (void)clazz;
  (void)view;
  if (env == NULL) return 0;
  // The Java MotionEvent carries the action + coordinates: read the
  // action via the MotionEvent.getAction cache slot (W5) and the
  // coordinates via lazy getX()/getY() (float JNI, W6) on the event's
  // own class. A failure on any read leaves that value at 0 -- the
  // event still fires (the touch happened; only its coordinates are
  // unknown). Coordinates are truncated to int pixels (the event pack
  // carries int64 slots only, same as the input pump).
  int32_t action = 0;
  float fx = 0.0f;
  float fy = 0.0f;
  void* mid = td_jni_cached_method(TD_JNI_CACHE_MOTION_EVENT_GET_ACTION);
  if (mid != NULL && event != NULL) {
    action = td_jni_call_int_method0(env, event, mid);
    if (td_jni_check_exception(env)) action = 0;
    void* ev_cls = td_jni_get_object_class(env, event);
    if (!td_jni_failed(env, ev_cls, "GetObjectClass (MotionEvent)")) {
      void* get_x = td_jni_get_method_id(env, ev_cls, "getX", "()F");
      void* get_y = td_jni_get_method_id(env, ev_cls, "getY", "()F");
      if (!td_jni_failed(env, get_x, "GetMethodID MotionEvent.getX") &&
          !td_jni_failed(env, get_y, "GetMethodID MotionEvent.getY")) {
        fx = td_jni_call_float_method(env, event, get_x);
        if (!td_jni_check_exception(env))
          fy = td_jni_call_float_method(env, event, get_y);
        td_jni_check_exception(env);
      }
      td_jni_delete_local_ref(env, ev_cls);
    }
  }
  TdArray* pack = td_make_pack(3);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = action;
  slots[1] = (int64_t)fx;
  slots[2] = (int64_t)fy;
  td_log(0, "overlay touch action %d (%d, %d)", (int)action, (int)fx,
         (int)fy);
  int64_t answer =
      td_event_fire(td_forwarder_handle(handle), TD_EVENT_OVERLAY_TOUCH, pack);
  return answer != 0 ? 1 : 0;
}

// ---------------------------------------------------------------------------
// D-INT-80: Activity-carrier input forwarders (dispatchTouchEvent /
// dispatchKeyEvent native halves). Same event numbers and pack
// shapes as the input pump (td_on_input), so handlers see identical
// events; the only difference is the event source (a Java
// MotionEvent/KeyEvent object instead of an AInputEvent).
// ---------------------------------------------------------------------------

// Finish the Activity. Native path: ANativeActivity_finish on the
// stored activity. Activity path: Activity.finish() via JNI on the
// carrier instance (there is no ANativeActivity to finish). The
// g_td_finished guard lives in the callers (td_on_input /
// td_on_key_event), not here.
static void td_activity_finish(void) {
  if (g_td_activity != NULL) {
    ANativeActivity_finish(g_td_activity);
    return;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) return;
  void* env = td_jni_env();
  if (env == NULL) return;
  void* cls = td_jni_get_object_class(env, activity);
  if (td_jni_failed(env, cls, "GetObjectClass (activity)")) return;
  void* mid = td_jni_get_method_id(env, cls, "finish", "()V");
  if (!td_jni_failed(env, mid, "GetMethodID Activity.finish")) {
    td_jni_call_void_method0(env, activity, mid);
    td_jni_check_exception(env);
  }
  td_jni_delete_local_ref(env, cls);
}

unsigned char td_on_touch_event(void* env, void* clazz, int64_t handle,
                                void* event) {
  (void)clazz;
  if (env == NULL || event == NULL) return 0;
  // Action via the MotionEvent.getAction cache slot (W5); coords
  // via lazy getX()/getY() (W6), same as td_on_overlay_touch.
  int32_t action = 0;
  float fx = 0.0f;
  float fy = 0.0f;
  void* mid = td_jni_cached_method(TD_JNI_CACHE_MOTION_EVENT_GET_ACTION);
  if (mid != NULL) {
    action = td_jni_call_int_method0(env, event, mid);
    if (td_jni_check_exception(env)) action = 0;
    void* ev_cls = td_jni_get_object_class(env, event);
    if (!td_jni_failed(env, ev_cls, "GetObjectClass (MotionEvent)")) {
      void* get_x = td_jni_get_method_id(env, ev_cls, "getX", "()F");
      void* get_y = td_jni_get_method_id(env, ev_cls, "getY", "()F");
      if (!td_jni_failed(env, get_x, "GetMethodID MotionEvent.getX") &&
          !td_jni_failed(env, get_y, "GetMethodID MotionEvent.getY")) {
        fx = td_jni_call_float_method(env, event, get_x);
        if (!td_jni_check_exception(env))
          fy = td_jni_call_float_method(env, event, get_y);
        td_jni_check_exception(env);
      }
      td_jni_delete_local_ref(env, ev_cls);
    }
  }
  int32_t act = action & 0xff;
  int32_t event_no = 0;
  if (act == 0 /* ACTION_DOWN */) event_no = TD_EVENT_TOUCH_DOWN;
  else if (act == 2 /* ACTION_MOVE */) event_no = TD_EVENT_TOUCH_MOVE;
  else if (act == 1 /* ACTION_UP */) event_no = TD_EVENT_TOUCH_UP;
  if (event_no == 0) return 0;
  TdArray* pack = td_make_pack(2);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = (int64_t)fx;
  slots[1] = (int64_t)fy;
  td_log(0, "dispatch touch action %d (%d, %d)", act, (int)fx, (int)fy);
  int64_t answer =
      td_event_fire(td_forwarder_handle(handle), event_no, pack);
  return answer != 0 ? 1 : 0;
}

unsigned char td_on_key_event(void* env, void* clazz, int64_t handle,
                              void* event) {
  (void)clazz;
  if (env == NULL || event == NULL) return 0;
  // Action + key code via lazy GetMethodID (KeyEvent has no fixed
  // cache slot; same lazy pattern as MotionEvent.getX/getY above).
  int32_t action = 0;
  int32_t code = 0;
  void* ev_cls = td_jni_get_object_class(env, event);
  if (!td_jni_failed(env, ev_cls, "GetObjectClass (KeyEvent)")) {
    void* get_action =
        td_jni_get_method_id(env, ev_cls, "getAction", "()I");
    void* get_code =
        td_jni_get_method_id(env, ev_cls, "getKeyCode", "()I");
    if (!td_jni_failed(env, get_action,
                       "GetMethodID KeyEvent.getAction") &&
        !td_jni_failed(env, get_code, "GetMethodID KeyEvent.getKeyCode")) {
      action = td_jni_call_int_method0(env, event, get_action);
      if (!td_jni_check_exception(env))
        code = td_jni_call_int_method0(env, event, get_code);
      td_jni_check_exception(env);
    }
    td_jni_delete_local_ref(env, ev_cls);
  }
  // BACK DOWN finishes once (g_td_finished guard, D-INT-26/64) and
  // is consumed without firing #按键按下 — same as td_on_input.
  if (code == 4 /* AKEYCODE_BACK */ && action == 0 /* ACTION_DOWN */) {
    if (g_td_finished == 0) {
      g_td_finished = 1;
      td_activity_finish();
    }
    return 1;
  }
  if (action != 0 /* ACTION_DOWN */ && action != 1 /* ACTION_UP */)
    return 0;
  int32_t event_no = (action == 0) ? TD_EVENT_KEY_DOWN : TD_EVENT_KEY_UP;
  TdArray* pack = td_make_pack(1);
  int64_t* slots = (int64_t*)pack->elems;
  slots[0] = code;
  td_log(0, "dispatch key code %d action %d", (int)code, (int)action);
  int64_t answer =
      td_event_fire(td_forwarder_handle(handle), event_no, pack);
  return answer != 0 ? 1 : 0;
}

// D-INT-80: nativeOnDestroy runtime half (the backend's Java_*
// forwarder branches here). Runs the destroy teardown on the given
// carrier Activity jobject (receiver unregister on the owner's
// Context + JS ref release).
void td_activity_destroy(void* env, void* clazz, void* activity) {
  (void)env;
  (void)clazz;
  td_on_destroy(activity);
}

// ---------------------------------------------------------------------------
// Permission / broadcast builtins (stage-2 §3, W5/W6). The compiler
// resolves the 活动 methods to these; see td_runtime.h.
// ---------------------------------------------------------------------------

// The running Activity instance as a jobject (its clazz); NULL when no
// activity is known (host runs, or before td_input_init). The
// Activity doubles as the Context for checkSelfPermission /
// registerReceiver. Non-static since D-INT-56: generated code calls
// it (CallBuiltin) to hand a $code method a legal Java object as its
// activity argument, instead of the native Tiecode activity struct
// pointer (which is not a Java object and segfaults inside framework
// constructors, e.g. TextToSpeech.<init>).
void* td_activity_jobject(void) {
  // D-75 H2: the Activity ref read holds g_td_sched_lock (design
  // §6.3) — it pairs with td_activity_init's locked swap, so a wake
  // never posts a ref that init is mid-replacing. Never call with the
  // lock already held (no call site does). The native-path fallback
  // reads g_td_activity, which td_input_init writes once at startup.
  pthread_mutex_lock(&g_td_sched_lock);
  void* obj = g_td_activity_jobject;
  pthread_mutex_unlock(&g_td_sched_lock);
  if (obj != NULL) return obj;
  return (g_td_activity != NULL) ? g_td_activity->clazz : NULL;
}

// ---------------------------------------------------------------------------
// D-INT-66: carrier field access for native code. The carrier is the
// canonical store for Activity fields (D-INT-56 materialises them
// there); the native object's copy is stale whenever @code wrote the
// field -- V15: @code stored the Intent in the carrier, native code
// read NULL from its own copy and the startActivityForResult
// intrinsic silently returned 0 (no picker); V17: native
// 本对象.计数 read the native copy 0->1 while $code updated the
// carrier 0->10, so the count never reached 11. The IR builder
// redirects an Activity `this` field access in a native function to
// these helpers (by string-table id: name + JNI descriptor), so both
// sides see one value. Fail-closed: any missing JNI/env/carrier/
// field logs and returns 0 (get) / no-ops (set); the caller then
// sees the field's zero value instead of crashing. Float/double
// values travel as raw bits in the int64_t (the IR builder does not
// redirect them yet -- no bitcast op -- so in practice only the
// integer/bool/object/Text paths are used).
// ---------------------------------------------------------------------------

static const char* td_field_name_from_table(int32_t id) {
  if (id < 0 || __td_string_table == NULL) return NULL;
  if (&__td_string_table_count != NULL &&
      id >= __td_string_table_count) {
    return NULL;
  }
  return __td_string_table[id].data;
}

// Resolve (env, carrier, fid) for a carrier field access. Returns 0
// (after logging) when anything is missing; the caller then
// fail-closes. The fid is a jfieldID (not a local ref): the class
// local ref is released here.
static int td_activity_field_resolve(int32_t name_id, int32_t sig_id,
                                     void** env_out, void** carrier_out,
                                     void** fid_out) {
  const char* name = td_field_name_from_table(name_id);
  const char* sig = td_field_name_from_table(sig_id);
  if (name == NULL || sig == NULL || name[0] == '\0' ||
      sig[0] == '\0') {
    td_log(1, "activity field: bad name/sig id (%d, %d)", (int)name_id,
           (int)sig_id);
    return 0;
  }
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "activity field %s: no JNIEnv", name);
    return 0;
  }
  void* carrier = td_activity_jobject();
  if (carrier == NULL) {
    td_log(1, "activity field %s: no activity", name);
    return 0;
  }
  void* cls = td_jni_get_object_class(env, carrier);
  if (td_jni_failed(env, cls, "GetObjectClass (activity field)")) {
    return 0;
  }
  void* fid = td_jni_get_field_id(env, cls, name, sig);
  td_jni_delete_local_ref(env, cls);
  if (td_jni_failed(env, fid, "GetFieldID (activity field)")) {
    td_log(1, "activity field %s: no such field (%s)", name, sig);
    return 0;
  }
  *env_out = env;
  *carrier_out = carrier;
  *fid_out = fid;
  return 1;
}

int64_t td_activity_field_get(int32_t name_id, int32_t sig_id) {
  void* env = NULL;
  void* carrier = NULL;
  void* fid = NULL;
  if (!td_activity_field_resolve(name_id, sig_id, &env, &carrier, &fid))
    return 0;
  const char* sig = td_field_name_from_table(sig_id);
  int64_t out = 0;
  switch (sig[0]) {
    case 'L':
    case '[':
      out = (int64_t)(intptr_t)td_jni_get_object_field(env, carrier, fid);
      break;
    case 'Z':
      out = td_jni_get_boolean_field(env, carrier, fid);
      break;
    case 'B':
      out = td_jni_get_byte_field(env, carrier, fid);
      break;
    case 'C':
      out = td_jni_get_char_field(env, carrier, fid);
      break;
    case 'S':
      out = td_jni_get_short_field(env, carrier, fid);
      break;
    case 'I':
      out = td_jni_get_int_field(env, carrier, fid);
      break;
    case 'J':
      out = td_jni_get_long_field(env, carrier, fid);
      break;
    case 'F': {
      float f = td_jni_get_float_field(env, carrier, fid);
      uint32_t bits = 0;
      memcpy(&bits, &f, sizeof(bits));
      out = (int64_t)bits;
      break;
    }
    case 'D': {
      double d = td_jni_get_double_field(env, carrier, fid);
      uint64_t bits = 0;
      memcpy(&bits, &d, sizeof(bits));
      out = (int64_t)bits;
      break;
    }
    default:
      td_log(1, "activity field get: bad descriptor %s", sig);
      return 0;
  }
  if (td_jni_check_exception_logged(env, "activity field get")) return 0;
  return out;
}

void td_activity_field_set(int32_t name_id, int32_t sig_id, int64_t value) {
  void* env = NULL;
  void* carrier = NULL;
  void* fid = NULL;
  if (!td_activity_field_resolve(name_id, sig_id, &env, &carrier, &fid))
    return;
  const char* sig = td_field_name_from_table(sig_id);
  switch (sig[0]) {
    case 'L':
    case '[':
      td_jni_set_object_field(env, carrier, fid, (void*)(intptr_t)value);
      break;
    case 'Z':
      td_jni_set_boolean_field(env, carrier, fid, (int32_t)value);
      break;
    case 'B':
      td_jni_set_byte_field(env, carrier, fid, (int32_t)value);
      break;
    case 'C':
      td_jni_set_char_field(env, carrier, fid, (int32_t)value);
      break;
    case 'S':
      td_jni_set_short_field(env, carrier, fid, (int32_t)value);
      break;
    case 'I':
      td_jni_set_int_field(env, carrier, fid, (int32_t)value);
      break;
    case 'J':
      td_jni_set_long_field(env, carrier, fid, value);
      break;
    case 'F': {
      uint32_t bits = (uint32_t)value;
      float f = 0.0f;
      memcpy(&f, &bits, sizeof(f));
      td_jni_set_float_field(env, carrier, fid, f);
      break;
    }
    case 'D': {
      uint64_t bits = (uint64_t)value;
      double d = 0.0;
      memcpy(&d, &bits, sizeof(d));
      td_jni_set_double_field(env, carrier, fid, d);
      break;
    }
    default:
      td_log(1, "activity field set: bad descriptor %s", sig);
      return;
  }
  td_jni_check_exception_logged(env, "activity field set");
}

// Text field get: the carrier stores a java.lang.String; native code
// wants a TdString*. Fetch the jstring via the generic get, then
// convert (NULL field -> NULL text).
int64_t td_activity_field_get_text(int32_t name_id, int32_t sig_id) {
  int64_t raw = td_activity_field_get(name_id, sig_id);
  if (raw == 0) return 0;
  void* env = td_jni_env();
  if (env == NULL) return 0;
  TdString* text = td_text_from_jstr(env, (void*)(intptr_t)raw);
  td_jni_check_exception(env);
  return (int64_t)(intptr_t)text;
}

// Text field set: convert the TdString* to a jstring, then store it.
// A NULL text stores a NULL String.
void td_activity_field_set_text(int32_t name_id, int32_t sig_id,
                                int64_t value) {
  if (value == 0) {
    td_activity_field_set(name_id, sig_id, 0);
    return;
  }
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "activity field set text: no JNIEnv");
    return;
  }
  const TdString* text = (const TdString*)(intptr_t)value;
  char* bytes = td_cstr_from_td(text);
  if (bytes == NULL) {
    td_activity_field_set(name_id, sig_id, 0);
    return;
  }
  void* jstr = td_jni_new_string_utf(env, bytes);
  if (td_jni_check_exception(env)) jstr = NULL;
  td_activity_field_set(name_id, sig_id, (int64_t)(intptr_t)jstr);
  if (jstr != NULL) td_jni_delete_local_ref(env, jstr);
}

// 第 4 阶段 C9：权限申请的内部实现（事件形态 td_request_permission
// 与任务形态 td_request_permission_task 共用同一请求路径；事件形态
// 是本函数的薄包装）。granted_sync 出参（可为 NULL）：置 1 表已授予、
// 事件已同步触发（S2-N15）、无待决请求；置 0 表申请已发出（结果经
// 回调到达）或失败（返回 0）。调用方据此决定任务形态的完成时机。
static int32_t td_request_permission_issue(void* handle,
                                           const TdString* permission,
                                           int32_t event_no,
                                           int32_t request_code,
                                           int* granted_sync) {
  if (granted_sync != NULL) *granted_sync = 0;
  if (handle == NULL || permission == NULL || permission->data == NULL)
    return 0;
  int64_t perm_len = permission->len < 0 ? 0 : permission->len;
  // D-INT-42: log the request at entry, before any early return, so
  // the next device log shows the handler reached this point even
  // when the request itself cannot go out.
  td_log(0, "request permission %.*s code=%d", (int)perm_len,
         permission->data, (int)request_code);
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "request permission %.*s: no JNIEnv", (int)perm_len,
           permission->data);
    return 0;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "request permission %.*s: no activity", (int)perm_len,
           permission->data);
    return 0;
  }
  void* check_mid =
      td_jni_cached_method(TD_JNI_CACHE_CHECK_PERMISSION);
  void* req_mid =
      td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS);
  if (check_mid == NULL && req_mid == NULL) {
    td_log(1, "request permission %.*s: no JNI bindings (cache empty)",
           (int)perm_len, permission->data);
    return 0;
  }
  char* perm_bytes = td_cstr_from_td(permission);
  if (perm_bytes == NULL) return 0;
  void* perm_jstr = td_jni_new_string_utf(env, perm_bytes);
  if (td_jni_failed(env, perm_jstr, "NewStringUTF (permission)")) {
    free(perm_bytes);
    return 0;
  }
  // Already granted? Fire synchronously (S2-N15), no dialog.
  int granted = 0;
  if (check_mid != NULL) {
    int32_t r = td_jni_call_int_method(env, activity, check_mid, perm_jstr);
    if (!td_jni_check_exception(env)) granted = (r == 0);
  }
  if (granted) {
    TdString* perm_text = td_string_from_cstr(perm_bytes, perm_len);
    TdArray* pack = td_make_pack(3);
    int64_t* slots = (int64_t*)pack->elems;
    slots[0] = (int64_t)(intptr_t)perm_text;
    slots[1] = 1;
    slots[2] = 0;
    td_log(0, "permission result %s granted=真 permanent=假", perm_bytes);
    td_event_fire(handle, event_no, pack);
    td_jni_delete_local_ref(env, perm_jstr);
    free(perm_bytes);
    if (granted_sync != NULL) *granted_sync = 1;
    return 1;
  }
  // Register the pending callback first (S2-N16: full -> false, no
  // event), then issue the request. A request that never goes out
  // (missing method, bad array, exception) drops its entry again so
  // a later callback for this code cannot fire a stale event.
  if (req_mid == NULL) {
    td_jni_delete_local_ref(env, perm_jstr);
    free(perm_bytes);
    return 0;
  }
  if (!td_request_register(TD_REQUEST_PERMISSION, request_code, handle,
                           event_no)) {
    td_log(1, "permission queue full");
    td_jni_delete_local_ref(env, perm_jstr);
    free(perm_bytes);
    return 0;
  }
  void* str_cls = td_jni_find_class(env, "java/lang/String");
  void* arr = NULL;
  if (!td_jni_failed(env, str_cls, "FindClass java/lang/String"))
    arr = td_jni_new_object_array(env, 1, str_cls, NULL);
  if (arr != NULL) {
    td_jni_set_object_array_element(env, arr, 0, perm_jstr);
    if (td_jni_check_exception(env)) arr = NULL;
  }
  if (arr == NULL) {
    td_request_remove(TD_REQUEST_PERMISSION, request_code);
    td_jni_delete_local_ref(env, perm_jstr);
    free(perm_bytes);
    return 0;
  }
  td_jni_call_void_method(env, activity, req_mid, arr, request_code);
  if (td_jni_check_exception_logged(env, "requestPermissions")) {
    td_request_remove(TD_REQUEST_PERMISSION, request_code);
    td_log(1, "permission request failed");
    td_jni_delete_local_ref(env, perm_jstr);
    free(perm_bytes);
    return 0;
  }
  td_log(0, "permission request %s code=%d", perm_bytes,
         (int)request_code);
  td_jni_delete_local_ref(env, perm_jstr);
  free(perm_bytes);
  return 1;
}

int32_t td_request_permission(void* handle, const TdString* permission,
                              int32_t event_no, int32_t request_code) {
  return td_request_permission_issue(handle, permission, event_no,
                                     request_code, NULL);
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C9：平台任务形态——权限（设计稿 §8.2、§9.2；契约见
// DEVIATIONS.md D-69–D-71）。
// ---------------------------------------------------------------------------

// 按 stdlib/权限.t 的类布局构造一个 权限结果 对象（虚表指针 @0、
// 已授予 @8、永久拒绝 @9，大小 16；常量见 td_runtime.h）：对象随
// 任务结果永生、不释放（无 GC，与任务对象同款）。虚表指针留 NULL
// （见 D-69：权限结果 无方法，字段访问不读虚表）。
static void* td_permission_result_new(int32_t granted, int32_t permanent) {
  char* obj = (char*)td_alloc(TD_PERMISSION_RESULT_SIZE);
  if (obj == NULL) td_panic_alloc(0, 0);
  memset(obj, 0, TD_PERMISSION_RESULT_SIZE);
  obj[TD_PERMISSION_RESULT_GRANTED_OFF] = granted ? 1 : 0;
  obj[TD_PERMISSION_RESULT_PERMANENT_OFF] = permanent ? 1 : 0;
  return obj;
}

void* td_request_permission_task(void* handle, const TdString* permission,
                                int32_t event_no, int32_t request_code) {
  if (handle == NULL || permission == NULL) return NULL;
  // 先建任务、再登记、最后发申请：登记失败（表满/句柄重复）或申请
  // 发不出去时，任务立即以通用码 1 失败——等待者经 `等待` 传播失败，
  // 不静默挂起（与事件形态“发不出去返回假、无事件”对应）。
  void* task = td_task_new_platform();
  if (task == NULL) return NULL;
  if (!td_task_registry_register((int64_t)request_code, task)) {
    td_task_fail(task, 1, NULL);
    return task;
  }
  int granted_sync = 0;
  int32_t rc = td_request_permission_issue(handle, permission, event_no,
                                           request_code, &granted_sync);
  if (rc == 0) {
    // 申请未发出：待决请求表里无条目，回调永不到达；任务失败，
    // 终态转移自动注销登记。
    td_task_fail(task, 1, NULL);
    return task;
  }
  if (granted_sync) {
    // 已授予：事件已同步触发；任务以 {真, 假} 完成（终态转移注销登记）。
    void* result = td_permission_result_new(1, 0);
    td_task_complete_with_result(task, (int64_t)(intptr_t)result);
  }
  // 否则申请已发出：任务挂起，结果经
  // td_task_dispatch_permission_result 到达。
  return task;
}

void td_task_dispatch_permission_result(int32_t request_code,
                                       int32_t granted, int32_t permanent) {
  void* task = td_task_registry_lookup((int64_t)request_code);
  if (task == NULL) {
    // 已终态/已注销（任务被取消、或重复/陈旧回调）：丢弃并打日志，
    // 不崩溃（与 td_event_fire 无订阅时丢弃一致）。
    td_log(1, "permission result: no pending task for code %d (dropped)",
           (int)request_code);
    return;
  }
  // 拒绝/永久拒绝不算任务失败：任务以 权限结果 正常完成（已授予假），
  // 调用方按字段分支（与事件形态语义一致）。
  void* result = td_permission_result_new(granted, permanent);
  td_task_complete_with_result(task, (int64_t)(intptr_t)result);
  // D-70（UI looper 方案 (ii)）：恢复已投递到等待者的归属调度器；
  // UI 归属的恢复只入队不唤醒（Activity 载体无 ALooper）。权限回调
  // 由 Android 在 UI 线程投递，故本函数在 UI 线程上被调时可同步排空
  // ——排空即在 UI 线程上执行恢复段（R-C7：不在回调线程直接跑状态机
  // 段，回调线程 = UI 线程时排空仍是 UI 线程执行）。非 UI 线程到达
  // 时不排空（队列留待 looper；Binder 线程回调的跨线程投递由 C13 的
  // post 机制接）。
  if (td_task_on_ui_thread()) td_task_drain_ui_resumes();
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C10：平台任务形态——TTS（设计稿 §8.3、§9.2；契约见
// DEVIATIONS.md D-72）。
// ---------------------------------------------------------------------------

void* td_tts_speak_task(void* tts_obj, const TdString* text) {
  if (tts_obj == NULL || text == NULL) return NULL;
  void* task = td_task_new_platform();
  if (task == NULL) return NULL;
  // 未就绪：任务立即失败，不挂起、不调 speak。错误码取就绪失败码
  // （最近一次 onInit 的状态码，如 -1；onInit 从未到达时取通用码 1）。
  // 注意：就绪失败码 -1 与取消码 TD_TASK_CANCELLED (-1) 数值相同，
  // 以任务状态（失败态 vs 已取消态）区分，不以错误码区分，见 D-72。
  if (!g_td_tts_ready) {
    int32_t code = g_td_tts_init_seen ? g_td_tts_init_status : 1;
    td_log(1, "tts speak: not ready (init status %d)", (int)code);
    td_task_fail(task, code, NULL);
    return task;
  }
  // 分配朗读序号并登记（句柄 = TD_TASK_HANDLE_TTS_BASE + 序号，
  // D-INT-104：与权限请求码段分开，见 td_runtime.h）：登记失败
  // （表满/句柄重复）时任务立即以通用码 1 失败，不静默挂起（同 D-71）。
  pthread_mutex_lock(&g_td_tts_lock);
  int64_t seq = ++g_td_tts_seq;
  pthread_mutex_unlock(&g_td_tts_lock);
  if (!td_task_registry_register(seq, task)) {
    td_task_fail(task, 1, NULL);
    return task;
  }
  char id_buf[32];
  snprintf(id_buf, sizeof(id_buf), "td-tts-%lld", (long long)seq);
  // JNI 调 speak(CharSequence, int, Bundle, String) -> int
  // （QUEUE_FLUSH = 0；Bundle 传 NULL——Java 允许；@code 传
  // new Bundle() 只因 @code 里 null 会被当作局部变量名，见 tts-demo
  // 注释）。方法 id 每次现查（不进 td_jni_init_cache 的缓存槽：
  // 朗读是低频调用，现查的开销可忽略；现查失败（NoSuchMethodError）
  // 时任务以通用码 1 失败，不静默挂起）。
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "tts speak: no JNIEnv");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* cls = td_jni_get_object_class(env, tts_obj);
  if (td_jni_failed(env, cls, "GetObjectClass (TextToSpeech)")) {
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* speak_mid = td_jni_get_method_id(
      env, cls, "speak",
      "(Ljava/lang/CharSequence;ILandroid/os/Bundle;Ljava/lang/String;)I");
  if (td_jni_failed(env, speak_mid, "GetMethodID TextToSpeech.speak")) {
    td_task_fail(task, 1, NULL);
    return task;
  }
  char* text_bytes = td_cstr_from_td(text);
  if (text_bytes == NULL) {
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* text_jstr = td_jni_new_string_utf(env, text_bytes);
  if (td_jni_failed(env, text_jstr, "NewStringUTF (tts text)")) {
    free(text_bytes);
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* id_jstr = td_jni_new_string_utf(env, id_buf);
  if (td_jni_failed(env, id_jstr, "NewStringUTF (tts utterance id)")) {
    td_jni_delete_local_ref(env, text_jstr);
    free(text_bytes);
    td_task_fail(task, 1, NULL);
    return task;
  }
  int32_t rc = td_jni_call_int_method4(env, tts_obj, speak_mid, text_jstr,
                                       0, NULL, id_jstr);
  int threw = td_jni_check_exception(env);
  td_jni_delete_local_ref(env, text_jstr);
  td_jni_delete_local_ref(env, id_jstr);
  free(text_bytes);
  if (threw) {
    td_log(1, "tts speak threw");
    td_task_fail(task, 1, NULL);
    return task;
  }
  if (rc != 0) {
    // speak 返回 ERROR：任务立即以 speak 返回值（TTS 侧状态码）失败。
    td_log(1, "tts speak returned %d", (int)rc);
    td_task_fail(task, rc, NULL);
    return task;
  }
  // 任务挂起：完成/失败经 td_task_dispatch_tts_done/error 到达。
  td_log(0, "tts speak %s", id_buf);
  return task;
}

void td_task_dispatch_tts_done(int64_t utterance_seq) {
  if (utterance_seq == 0) return;  // 非任务话语编号，不分发
  void* task = td_task_registry_lookup(utterance_seq);
  if (task == NULL) {
    // 已终态/已注销（任务被取消、或重复/陈旧回调）：丢弃并打日志，
    // 不崩溃（与 td_event_fire 无订阅时丢弃一致）。
    td_log(1, "tts done: no pending task for utterance %lld (dropped)",
           (long long)utterance_seq);
    return;
  }
  // 任务<空>：无结果值，直接以空完成（td_task_complete 的终态转移
  // 注销登记、唤醒等待者）。
  td_task_complete(task);
  // D-70（UI looper 方案 (ii)）同款：恢复已投递到等待者的归属调度
  // 器；调用线程是 UI 线程时同步排空（排空即在 UI 线程上执行恢复
  // 段）。TTS 回调由 Android 在 Binder 线程投递——非 UI 线程到达时
  // 不排空，队列留待 looper；跨线程投递由 C13 的 post 机制接
  // （第 4 阶段 C13 订正：post 机制不在 C13 范围，未做，见
  // DEVIATIONS.md D-73 末段）。
  if (td_task_on_ui_thread()) td_task_drain_ui_resumes();
}

void td_task_dispatch_tts_error(int64_t utterance_seq) {
  if (utterance_seq == 0) return;  // 非任务话语编号，不分发
  void* task = td_task_registry_lookup(utterance_seq);
  if (task == NULL) {
    td_log(1, "tts error: no pending task for utterance %lld (dropped)",
           (long long)utterance_seq);
    return;
  }
  // onError 的一参形态不带状态码：任务以通用码 1 失败（S4-C2 (b1)）。
  td_task_fail(task, 1, NULL);
  if (td_task_on_ui_thread()) td_task_drain_ui_resumes();
}

// D-INT-104：话语被停止的分发器（td_on_tts_stop 调）。已开始播放
// 后被停止/冲掉的话语只走 onStop——无此分发时任务永挂起、登记条目
// 永泄漏（32 槽满后全部任务登记失败）。未播完不是成功完成：任务
// 以通用码 1 失败（与 onError 同款，见 S4-C2 (b1)）；等待者经
// `等待` 传播该失败，不静默挂死。查不到（已终态/已注销）丢弃并打
// 日志，不崩溃；排空规则同 td_task_dispatch_tts_done。
void td_task_dispatch_tts_stop(int64_t utterance_seq) {
  if (utterance_seq == 0) return;  // 非任务话语编号，不分发
  void* task = td_task_registry_lookup(utterance_seq);
  if (task == NULL) {
    td_log(1, "tts stop: no pending task for utterance %lld (dropped)",
           (long long)utterance_seq);
    return;
  }
  td_task_fail(task, 1, NULL);
  if (td_task_on_ui_thread()) td_task_drain_ui_resumes();
}

// 测试专用复位：就绪状态清零、朗读序号复位到
// TD_TASK_HANDLE_TTS_BASE（登记表由 td_test_reset_tasks 清；任务
// 对象本身不释放，见该函数注释）。
void td_test_reset_tts(void) {
  g_td_tts_init_status = 0;
  g_td_tts_init_seen = 0;
  g_td_tts_ready = 0;
  pthread_mutex_lock(&g_td_tts_lock);
  g_td_tts_seq = TD_TASK_HANDLE_TTS_BASE;
  pthread_mutex_unlock(&g_td_tts_lock);
}

// ---------------------------------------------------------------------------
// 第 4 阶段 B1-1：通知任务形态（设计稿 §3；契约见 DEVIATIONS.md D-81）。
// ---------------------------------------------------------------------------

// 读一个 int 型静态字段（Build.VERSION.SDK_INT、
// android.R$drawable.ic_dialog_info）：FindClass → GetStaticFieldID
// ("I") → GetStaticIntField。任一步失败（类/字段不存在、JNI 槽缺失、
// 挂起异常）返 -1——SDK_INT 与框架 drawable id 永不为 -1，故 -1 可作
// “未知”哨兵。失败一律先 ExceptionDescribe 再 clear
// （td_jni_failed / td_jni_check_exception_logged 的口径，D-INT-45
// 以来的规矩），记 td_log 错误行。
static int32_t td_jni_read_static_int(void* env, const char* class_name,
                                      const char* field_name) {
  void* cls = td_jni_find_class(env, class_name);
  if (td_jni_failed(env, cls, "FindClass (static int field)")) return -1;
  void* fid = td_jni_get_static_field_id(env, cls, field_name, "I");
  if (td_jni_failed(env, fid, "GetStaticFieldID")) {
    td_jni_delete_local_ref(env, cls);
    return -1;
  }
  int32_t value = td_jni_get_static_int_field(env, cls, fid);
  if (td_jni_check_exception_logged(env, "GetStaticIntField")) {
    td_jni_delete_local_ref(env, cls);
    return -1;
  }
  td_jni_delete_local_ref(env, cls);
  return value;
}

void* td_notify_post_task(void* handle, const TdString* title,
                          const TdString* body) {
  if (handle == NULL || title == NULL || body == NULL) return NULL;
  // 建平台任务 → 同步发送 → 成功完成 / 失败（-1/-2/1）。不登记——
  // 发送是同步完成，没有后续回调来完成它，故不进 td_task_registry
  // （与权限“已授予同步完成”路径同款，见 D-81）。
  void* task = td_task_new_platform();
  if (task == NULL) return NULL;
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "notify post: no JNIEnv");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "notify post: no activity");
    td_task_fail(task, 1, NULL);
    return task;
  }
  // SDK >= 33 才查 POST_NOTIFICATIONS（设计稿 §3.4）：API 26–32 无此
  // 运行时权限，checkSelfPermission 对不存在的权限名返 DENIED，会误
  // 判。SDK 读不到（-1）时按 >= 33 处理——宁可多查一次权限，不在未
  // 知 SDK 上无校验发送。未授予时任务立即以 -1 失败（与取消码 -1 以
  // 任务状态区分，D-72 同款规则）；查不出去（缓存空、抛异常）时以
  // 通用码 1 失败。
  int32_t sdk =
      td_jni_read_static_int(env, "android/os/Build$VERSION", "SDK_INT");
  if (sdk < 0 || sdk >= 33) {
    void* check_mid =
        td_jni_cached_method(TD_JNI_CACHE_CHECK_PERMISSION);
    if (check_mid == NULL) {
      td_log(1, "notify post: no JNI bindings (check permission cache "
                "empty)");
      td_task_fail(task, 1, NULL);
      return task;
    }
    void* perm_jstr = td_jni_new_string_utf(
        env, "android.permission.POST_NOTIFICATIONS");
    if (td_jni_failed(env, perm_jstr,
                      "NewStringUTF (notify permission)")) {
      td_task_fail(task, 1, NULL);
      return task;
    }
    // td_check_permission 同款调用形态：PERMISSION_GRANTED == 0；
    // 抛异常时按 DENIED 计（fail-closed，见 td_check_permission）。
    int32_t granted = td_jni_call_int_method(env, activity, check_mid,
                                             perm_jstr);
    if (td_jni_check_exception(env)) granted = 1;
    td_jni_delete_local_ref(env, perm_jstr);
    if (granted != 0) {
      td_log(1, "notify post: not authorized (POST_NOTIFICATIONS denied)");
      td_task_fail(task, -1, NULL);
      return task;
    }
  }
  char* title_bytes = td_cstr_from_td(title);
  char* body_bytes = td_cstr_from_td(body);
  if (title_bytes == NULL || body_bytes == NULL) {
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: bad title/body string");
    td_task_fail(task, 1, NULL);
    return task;
  }
  // NotificationManager：Activity.getSystemService("notification")。
  void* activity_cls = td_jni_get_object_class(env, activity);
  if (td_jni_failed(env, activity_cls, "GetObjectClass (activity)")) {
    free(title_bytes);
    free(body_bytes);
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* service_mid = td_jni_get_method_id(
      env, activity_cls, "getSystemService",
      "(Ljava/lang/String;)Ljava/lang/Object;");
  if (td_jni_failed(env, service_mid,
                    "GetMethodID Context.getSystemService")) {
    td_jni_delete_local_ref(env, activity_cls);
    free(title_bytes);
    free(body_bytes);
    td_task_fail(task, 1, NULL);
    return task;
  }
  td_jni_delete_local_ref(env, activity_cls);
  void* service_name = td_jni_new_string_utf(env, "notification");
  if (td_jni_failed(env, service_name,
                    "NewStringUTF (notification service)")) {
    free(title_bytes);
    free(body_bytes);
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* manager =
      td_jni_call_object_method1(env, activity, service_mid, service_name);
  td_jni_delete_local_ref(env, service_name);
  if (td_jni_failed(env, manager,
                    "Context.getSystemService(notification)")) {
    free(title_bytes);
    free(body_bytes);
    td_task_fail(task, 1, NULL);
    return task;
  }
  // 固定默认渠道（设计稿 §3.3）：id tiedirect-default，名 通知，
  // 重要度 IMPORTANCE_DEFAULT = 3，首次发送时自动创建。频道创建调用
  // 失败（类/构造/调用任一步）时任务以 -2 失败。
  void* channel_cls =
      td_jni_find_class(env, "android/app/NotificationChannel");
  if (td_jni_failed(env, channel_cls, "FindClass NotificationChannel")) {
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: channel class missing");
    td_task_fail(task, -2, NULL);
    return task;
  }
  void* channel_ctor = td_jni_get_method_id(
      env, channel_cls, "<init>",
      "(Ljava/lang/String;Ljava/lang/CharSequence;I)V");
  if (td_jni_failed(env, channel_ctor,
                    "GetMethodID NotificationChannel.<init>")) {
    td_jni_delete_local_ref(env, channel_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: channel constructor missing");
    td_task_fail(task, -2, NULL);
    return task;
  }
  void* channel_id = td_jni_new_string_utf(env, "tiedirect-default");
  void* channel_name = td_jni_new_string_utf(env, "通知");
  if (td_jni_failed(env, channel_id,
                    "NewStringUTF (notification channel id)") ||
      td_jni_failed(env, channel_name,
                    "NewStringUTF (notification channel name)")) {
    if (channel_id != NULL) td_jni_delete_local_ref(env, channel_id);
    if (channel_name != NULL) td_jni_delete_local_ref(env, channel_name);
    td_jni_delete_local_ref(env, channel_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: channel strings failed");
    td_task_fail(task, -2, NULL);
    return task;
  }
  void* channel = td_jni_new_object3(env, channel_cls, channel_ctor,
                                     channel_id, channel_name, 3);
  td_jni_delete_local_ref(env, channel_id);
  td_jni_delete_local_ref(env, channel_name);
  td_jni_delete_local_ref(env, channel_cls);
  if (td_jni_failed(env, channel, "NewObject NotificationChannel")) {
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: channel construction failed");
    td_task_fail(task, -2, NULL);
    return task;
  }
  void* manager_cls = td_jni_get_object_class(env, manager);
  if (td_jni_failed(env, manager_cls,
                    "GetObjectClass (NotificationManager)")) {
    td_jni_delete_local_ref(env, channel);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: manager class missing");
    td_task_fail(task, -2, NULL);
    return task;
  }
  void* create_mid = td_jni_get_method_id(
      env, manager_cls, "createNotificationChannel",
      "(Landroid/app/NotificationChannel;)V");
  if (td_jni_failed(env, create_mid,
                    "GetMethodID createNotificationChannel")) {
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, channel);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: createNotificationChannel missing");
    td_task_fail(task, -2, NULL);
    return task;
  }
  td_jni_call_void_method1(env, manager, create_mid, channel);
  td_jni_delete_local_ref(env, channel);
  if (td_jni_check_exception_logged(env, "createNotificationChannel")) {
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: createNotificationChannel failed");
    td_task_fail(task, -2, NULL);
    return task;
  }
  // 小图标：框架 drawable android.R$drawable.ic_dialog_info，运行时
  // JNI 解析（设计稿 §3.3；S4-B1-8 (a)）。解析失败时以通用码 1
  // 失败——无有效小图标时 notify() 会抛 IllegalArgumentException，
  // 不如在解析点就失败。
  int32_t icon =
      td_jni_read_static_int(env, "android/R$drawable", "ic_dialog_info");
  if (icon < 0) {
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: cannot resolve ic_dialog_info");
    td_task_fail(task, 1, NULL);
    return task;
  }
  // Notification.Builder(活动, "tiedirect-default")，标题 + 正文只含
  // 文本；build() 后 notify(1, notification)（固定通知 id 1，同 id
  // 覆盖旧通知）。Builder 构造/填充/build/notify 任一步失败时以通用
  // 码 1 失败。
  void* builder_cls =
      td_jni_find_class(env, "android/app/Notification$Builder");
  if (td_jni_failed(env, builder_cls, "FindClass Notification$Builder")) {
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: builder class missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* builder_ctor = td_jni_get_method_id(
      env, builder_cls, "<init>",
      "(Landroid/content/Context;Ljava/lang/String;)V");
  if (td_jni_failed(env, builder_ctor,
                    "GetMethodID Notification.Builder.<init>")) {
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: builder constructor missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* builder_channel_id =
      td_jni_new_string_utf(env, "tiedirect-default");
  if (td_jni_failed(env, builder_channel_id,
                    "NewStringUTF (builder channel id)")) {
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: builder channel id failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* builder = td_jni_new_object2(env, builder_cls, builder_ctor,
                                     activity, builder_channel_id);
  td_jni_delete_local_ref(env, builder_channel_id);
  if (td_jni_failed(env, builder, "NewObject Notification.Builder")) {
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    free(title_bytes);
    free(body_bytes);
    td_log(1, "notify post: builder construction failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* title_jstr = td_jni_new_string_utf(env, title_bytes);
  void* body_jstr = td_jni_new_string_utf(env, body_bytes);
  free(title_bytes);
  free(body_bytes);
  if (td_jni_failed(env, title_jstr, "NewStringUTF (notify title)") ||
      td_jni_failed(env, body_jstr, "NewStringUTF (notify body)")) {
    if (title_jstr != NULL) td_jni_delete_local_ref(env, title_jstr);
    if (body_jstr != NULL) td_jni_delete_local_ref(env, body_jstr);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: title/body strings failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* title_mid = td_jni_get_method_id(
      env, builder_cls, "setContentTitle",
      "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;");
  if (td_jni_failed(env, title_mid, "GetMethodID setContentTitle")) {
    td_jni_delete_local_ref(env, title_jstr);
    td_jni_delete_local_ref(env, body_jstr);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: setContentTitle missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* title_ret =
      td_jni_call_object_method1(env, builder, title_mid, title_jstr);
  if (td_jni_failed(env, title_ret, "Builder.setContentTitle")) {
    td_jni_delete_local_ref(env, title_jstr);
    td_jni_delete_local_ref(env, body_jstr);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: setContentTitle failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  if (title_ret != NULL) td_jni_delete_local_ref(env, title_ret);
  void* body_mid = td_jni_get_method_id(
      env, builder_cls, "setContentText",
      "(Ljava/lang/CharSequence;)Landroid/app/Notification$Builder;");
  if (td_jni_failed(env, body_mid, "GetMethodID setContentText")) {
    td_jni_delete_local_ref(env, title_jstr);
    td_jni_delete_local_ref(env, body_jstr);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: setContentText missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* body_ret =
      td_jni_call_object_method1(env, builder, body_mid, body_jstr);
  if (td_jni_failed(env, body_ret, "Builder.setContentText")) {
    td_jni_delete_local_ref(env, title_jstr);
    td_jni_delete_local_ref(env, body_jstr);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: setContentText failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  if (body_ret != NULL) td_jni_delete_local_ref(env, body_ret);
  td_jni_delete_local_ref(env, title_jstr);
  td_jni_delete_local_ref(env, body_jstr);
  void* icon_mid = td_jni_get_method_id(
      env, builder_cls, "setSmallIcon",
      "(I)Landroid/app/Notification$Builder;");
  if (td_jni_failed(env, icon_mid, "GetMethodID setSmallIcon")) {
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: setSmallIcon missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* icon_ret =
      td_jni_call_object_method_int(env, builder, icon_mid, icon);
  if (td_jni_failed(env, icon_ret, "Builder.setSmallIcon")) {
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: setSmallIcon failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  if (icon_ret != NULL) td_jni_delete_local_ref(env, icon_ret);
  void* build_mid = td_jni_get_method_id(
      env, builder_cls, "build", "()Landroid/app/Notification;");
  if (td_jni_failed(env, build_mid, "GetMethodID Notification.build")) {
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: build missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* notification =
      td_jni_call_object_method(env, builder, build_mid);
  if (td_jni_failed(env, notification, "Builder.build")) {
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: build failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  void* notify_mid = td_jni_get_method_id(
      env, manager_cls, "notify", "(ILandroid/app/Notification;)V");
  if (td_jni_failed(env, notify_mid, "GetMethodID NotificationManager.notify")) {
    td_jni_delete_local_ref(env, notification);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: notify missing");
    td_task_fail(task, 1, NULL);
    return task;
  }
  td_jni_call_void_method_int_object(env, manager, notify_mid, 1,
                                     notification);
  if (td_jni_check_exception_logged(env, "NotificationManager.notify")) {
    td_jni_delete_local_ref(env, notification);
    td_jni_delete_local_ref(env, builder);
    td_jni_delete_local_ref(env, builder_cls);
    td_jni_delete_local_ref(env, manager_cls);
    td_jni_delete_local_ref(env, manager);
    td_log(1, "notify post: notify failed");
    td_task_fail(task, 1, NULL);
    return task;
  }
  td_jni_delete_local_ref(env, notification);
  td_jni_delete_local_ref(env, builder);
  td_jni_delete_local_ref(env, builder_cls);
  td_jni_delete_local_ref(env, manager_cls);
  td_jni_delete_local_ref(env, manager);
  // 发送完成即完成（设计稿 §3.1/§3.5）：`notify()` 未抛错即任务完成
  // （空 的位模式 0）；不追踪点击。发送在调用线程执行，不另起线程、
  // 不进工作池。
  td_log(0, "notify posted");
  td_task_complete_with_result(task, 0);
  return task;
}

int32_t td_check_permission(const TdString* permission) {
  if (permission == NULL || permission->data == NULL) return 0;
  void* env = td_jni_env();
  if (env == NULL) return 0;
  void* activity = td_activity_jobject();
  if (activity == NULL) return 0;
  void* mid = td_jni_cached_method(TD_JNI_CACHE_CHECK_PERMISSION);
  if (mid == NULL) return 0;
  char* bytes = td_cstr_from_td(permission);
  if (bytes == NULL) return 0;
  void* jstr = td_jni_new_string_utf(env, bytes);
  int32_t result = 1;  // PERMISSION_DENIED: the fail-closed default.
  if (jstr != NULL) {
    result = td_jni_call_int_method(env, activity, mid, jstr);
    if (td_jni_check_exception(env)) result = 1;
    td_jni_delete_local_ref(env, jstr);
  }
  free(bytes);
  return result == 0 ? 1 : 0;  // PERMISSION_GRANTED == 0
}

int32_t td_should_show_rationale(const TdString* permission) {
  if (permission == NULL || permission->data == NULL) return 0;
  void* env = td_jni_env();
  if (env == NULL) return 0;
  void* activity = td_activity_jobject();
  if (activity == NULL) return 0;
  void* mid =
      td_jni_cached_method(TD_JNI_CACHE_SHOULD_SHOW_RATIONALE);
  if (mid == NULL) return 0;
  char* bytes = td_cstr_from_td(permission);
  if (bytes == NULL) return 0;
  void* jstr = td_jni_new_string_utf(env, bytes);
  unsigned char show = 0;
  if (jstr != NULL) {
    show = td_jni_call_boolean_method(env, activity, mid, jstr);
    if (td_jni_check_exception(env)) show = 0;
    td_jni_delete_local_ref(env, jstr);
  }
  free(bytes);
  return show != 0 ? 1 : 0;
}

// 第 3 段 W6：启动活动并等待返回（§7.2，活动.启动活动并等待返回）。
// Registers the pending callback first (S2-N16: full -> false, no
// event), then issues Activity.startActivityForResult(intent, code)
// via the cached slot 9. A request that never goes out (missing
// method, exception) drops its entry again so a later callback for
// this code cannot fire a stale event. The result arrives through
// td_on_activity_result, which fires #获得返回数据(request_code,
// result_code, data_text, intent). intent is the user's Intent
// jobject (a binding object, owned by the caller's frame); NULL
// intent -> 0 (startActivityForResult would throw).
int32_t td_start_activity_for_result(void* handle, void* intent,
                                     int32_t event_no,
                                     int32_t request_code) {
  if (handle == NULL || intent == NULL) return 0;
  td_log(0, "start activity for result code=%d", (int)request_code);
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "start activity for result: no JNIEnv");
    return 0;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "start activity for result: no activity");
    return 0;
  }
  void* mid =
      td_jni_cached_method(TD_JNI_CACHE_START_ACTIVITY_FOR_RESULT);
  if (mid == NULL) {
    td_log(1, "start activity for result: no JNI bindings (cache empty)");
    return 0;
  }
  if (!td_request_register(TD_REQUEST_ACTIVITY_RESULT, request_code,
                           handle, event_no)) {
    td_log(1, "activity result queue full");
    return 0;
  }
  td_jni_call_void_method(env, activity, mid, intent, request_code);
  if (td_jni_check_exception_logged(env, "startActivityForResult")) {
    td_request_remove(TD_REQUEST_ACTIVITY_RESULT, request_code);
    td_log(1, "start activity for result failed");
    return 0;
  }
  td_log(0, "start activity for result code=%d sent", (int)request_code);
  return 1;
}

// Derive and resolve the carrier receiver class from the running
// Activity's runtime class: "<pkg>.TieDirectActivity" ->
// "<pkg>.TieDirectReceiver" (D-INT-42). The runtime never learns the app
// package any other way (the carrier Activity instance IS the running
// activity, and its class name carries the package). The receiver class
// is resolved through the Activity's own class loader: FindClass from
// native code resolves via the boot loader and cannot see app DEX
// classes (D-INT-28, proven by the W0 probe on this device). Shared by
// td_register_receiver and td_register_carrier_natives (D-INT-45).
// Uses GetObjectClass, never FindClass: GetObjectClass of a Class object
// yields java/lang/Class (the class of the Class object), and
// GetObjectClass of the loader yields its ClassLoader subclass, so both
// lookups below are correct without any FindClass call -- and
// td_input_init's FindClass count stays at the 13 cache slots. Returns
// NULL (with a log line) when the activity is not a carrier or the
// carrier class is absent; the returned class is a local ref owned by
// the caller. quiet_missing: when non-zero, a missing carrier class is
// treated as an expected probe miss (D-INT-45: a carrier-less app has
// no carrier class): the ClassNotFoundException is cleared quietly,
// with no warn and no sticky error flag, and the caller logs an
// info-level skip. When zero (td_register_receiver), the miss is loud,
// as before -- there the user explicitly asked for a receiver.
static void* td_carrier_class_by_suffix(void* env, void* activity_class,
                                        const char* suffix,
                                        int quiet_missing) {
  void* class_class = td_jni_get_object_class(env, activity_class);
  if (td_jni_failed(env, class_class, "GetObjectClass (java/lang/Class)"))
    return NULL;
  void* get_name = td_jni_get_method_id(env, class_class, "getName",
                                        "()Ljava/lang/String;");
  if (td_jni_failed(env, get_name, "GetMethodID Class.getName")) return NULL;
  void* name_jstr =
      td_jni_call_object_method(env, activity_class, get_name);
  if (td_jni_failed(env, name_jstr, "Class.getName call")) return NULL;
  int64_t name_len = 0;
  char* name = td_jni_copy_string(env, name_jstr, &name_len);
  td_jni_delete_local_ref(env, name_jstr);
  if (name == NULL) {
    td_log(1, "carrier class: activity class name unreadable");
    return NULL;
  }
  // "com.example.demo.TieDirectActivity" (dots) -> the carrier binary
  // name "com.example.demo<Suffix>" (dots: ClassLoader.loadClass
  // takes the binary name, not the slash form). The suffixes differ in
  // length (18..28 chars), so the new name is rebuilt, not patched in
  // place (stage-3 W5 generalization of the receiver-only swap).
  const char* kActivitySuffix = ".TieDirectActivity";
  size_t nlen = strlen(name);
  size_t alen = strlen(kActivitySuffix);
  size_t slen = strlen(suffix);
  if (nlen <= alen || strcmp(name + nlen - alen, kActivitySuffix) != 0) {
    td_log(1, "carrier class %s: activity is not a TieDirect carrier (%s)",
           suffix, name);
    free(name);
    return NULL;
  }
  size_t new_len = nlen - alen + slen;
  char* carrier_name = (char*)td_alloc((int64_t)new_len + 1);
  if (carrier_name == NULL) td_panic_alloc(0, 0);
  memcpy(carrier_name, name, nlen - alen);
  memcpy(carrier_name + nlen - alen, suffix, slen + 1);
  free(name);
  void* get_loader = td_jni_get_method_id(env, class_class,
                                          "getClassLoader",
                                          "()Ljava/lang/ClassLoader;");
  if (td_jni_failed(env, get_loader, "GetMethodID Class.getClassLoader")) {
    free(carrier_name);
    return NULL;
  }
  void* loader = td_jni_call_object_method(env, activity_class, get_loader);
  if (td_jni_failed(env, loader, "Class.getClassLoader call")) {
    free(carrier_name);
    return NULL;
  }
  void* loader_class = td_jni_get_object_class(env, loader);
  if (td_jni_failed(env, loader_class,
                    "GetObjectClass (java/lang/ClassLoader)")) {
    free(carrier_name);
    return NULL;
  }
  void* load_class = td_jni_get_method_id(env, loader_class, "loadClass",
                                          "(Ljava/lang/String;)Ljava/lang/Class;");
  if (td_jni_failed(env, load_class, "GetMethodID ClassLoader.loadClass")) {
    free(carrier_name);
    return NULL;
  }
  void* carrier_name_jstr = td_jni_new_string_utf(env, carrier_name);
  if (td_jni_failed(env, carrier_name_jstr,
                    "NewStringUTF (carrier class name)")) {
    free(carrier_name);
    return NULL;
  }
  void* carrier_class =
      td_jni_call_object_method1(env, loader, load_class, carrier_name_jstr);
  td_jni_delete_local_ref(env, carrier_name_jstr);
  if (carrier_class == NULL) {
    if (quiet_missing) {
      // Absence is the expected state here; clear quietly (a loadClass
      // failure for any other reason is swallowed the same way -- the
      // carrier is a generated carrier class with no static
      // initializer, so in practice absence is the only cause).
      td_jni_clear_exception(env);
    } else {
      td_jni_failed(env, NULL, "ClassLoader.loadClass");
    }
    free(carrier_name);
    return NULL;
  }
  if (td_jni_check_exception(env)) {
    free(carrier_name);
    return NULL;
  }
  free(carrier_name);
  return carrier_class;
}

// The receiver is one suffix of the generic helper above (D-INT-42).
static void* td_carrier_receiver_class(void* env, void* activity_class,
                                       int quiet_missing) {
  return td_carrier_class_by_suffix(env, activity_class,
                                    ".TieDirectReceiver", quiet_missing);
}

// Load an app (DEX) class by dotted binary name via the Activity class
// loader (stage-3 W4; see td_runtime.h). Same dance as
// td_carrier_receiver_class, minus the receiver-name suffix swap:
// activity -> GetObjectClass -> getClassLoader -> loadClass(name).
// Returns a LOCAL ref; NULL on failure (exception described + cleared,
// last JNI error set — td_jni_failed).
void* td_jni_load_app_class(const char* dotted_name) {
  if (dotted_name == NULL || dotted_name[0] == '\0') return NULL;
  void* env = td_jni_env();
  if (env == NULL) return NULL;
  // D-INT-83: the activity object is td_activity_jobject() in both
  // paths (native: g_td_activity->clazz; Activity: the stored global
  // ref). Checking g_td_activity here left the Activity carrier with
  // no way to load any app class: the $code holder load (CallCode
  // lazy init) failed, so $code$0 never ran, and the JS bridge class
  // registration failed with it.
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "load app class: no activity");
    return NULL;
  }
  void* activity_class = activity;
  void* class_class = td_jni_get_object_class(env, activity_class);
  if (td_jni_failed(env, class_class, "GetObjectClass (java/lang/Class)"))
    return NULL;
  void* get_loader = td_jni_get_method_id(env, class_class, "getClassLoader",
                                          "()Ljava/lang/ClassLoader;");
  if (td_jni_failed(env, get_loader, "GetMethodID Class.getClassLoader"))
    return NULL;
  void* loader = td_jni_call_object_method(env, activity_class, get_loader);
  if (td_jni_failed(env, loader, "Class.getClassLoader call")) return NULL;
  void* loader_class = td_jni_get_object_class(env, loader);
  if (td_jni_failed(env, loader_class,
                    "GetObjectClass (java/lang/ClassLoader)"))
    return NULL;
  void* load_class = td_jni_get_method_id(env, loader_class, "loadClass",
                                          "(Ljava/lang/String;)Ljava/lang/Class;");
  if (td_jni_failed(env, load_class, "GetMethodID ClassLoader.loadClass"))
    return NULL;
  void* name_jstr = td_jni_new_string_utf(env, dotted_name);
  if (td_jni_failed(env, name_jstr, "NewStringUTF (app class name)"))
    return NULL;
  void* cls = td_jni_call_object_method1(env, loader, load_class, name_jstr);
  td_jni_delete_local_ref(env, name_jstr);
  if (cls == NULL) {
    td_jni_failed(env, NULL, "ClassLoader.loadClass");
    return NULL;
  }
  if (td_jni_check_exception(env)) return NULL;
  return cls;
}

// Register the native methods of one JS interface class (stage-3 W5,
// design §4.3; see td_runtime.h). The class is loaded by dotted name
// via the Activity class loader; each method is probed with
// GetStaticMethodID first (D-INT-46: miss = info-level skip after
// describing the exception) and only the declared ones are
// registered. Returns the number registered, or -1 when the class
// itself cannot be loaded.
int32_t td_register_natives_for_class(const char* dotted_name,
                                      const TdJNINativeMethod* methods,
                                      int32_t count) {
  if (dotted_name == NULL || methods == NULL || count <= 0) return -1;
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "register natives for class: no JNIEnv");
    return -1;
  }
  void* cls = td_jni_load_app_class(dotted_name);
  if (cls == NULL) {
    td_log(1, "register natives for class: cannot load %s", dotted_name);
    return -1;
  }
  int32_t registered = 0;
  for (int32_t i = 0; i < count; ++i) {
    const TdJNINativeMethod* m = &methods[i];
    void* mid = td_jni_get_static_method_id(env, cls, m->name, m->signature);
    if (mid == NULL) {
      td_jni_describe_exception(env);
      td_set_last_jni_error(0);
      td_log(0, "register natives: %s not declared, skipped", m->name);
      continue;
    }
    if (td_jni_register_natives(env, cls, m, 1) == 0) {
      td_log(0, "registered native %s %s", m->name, m->signature);
      ++registered;
    } else {
      td_jni_describe_exception(env);
      td_log(1, "register natives failed: %s", m->name);
    }
  }
  td_jni_delete_local_ref(env, cls);
  return registered;
}

// JS interface instances (stage-3 W5, design §4.3): the WebView holds
// only a weak reference to the object passed to addJavascriptInterface,
// so the runtime keeps a global ref per JS interface instance (same
// .bss global-ref shape as the stage-2 receiver hold, §3.5). Capped
// at 16 instances; a 17th hold logs a warn and returns 0. Release-all
// runs on the onDestroy hook (same hook as the receiver unregister,
// C-8). The table is file scope so td_test_reset_jni can forget it
// (fresh-process semantics, same as the JNI cache).
#define TD_JS_INTERFACE_MAX 16
static void* g_td_js_interfaces[TD_JS_INTERFACE_MAX];
static int32_t g_td_js_interface_count = 0;

// Forward: append a global ref to the JS hold table, defined with the
// W6 trampoline helpers below (shared by td_js_interface_hold and
// td_js_interface_wrap).
static int td_js_hold_append(void* global);

int32_t td_js_interface_hold(void* instance) {
  if (instance == NULL) return 0;
  if (g_td_js_interface_count >= TD_JS_INTERFACE_MAX) {
    td_log(1, "js interface hold table full (%d)", TD_JS_INTERFACE_MAX);
    return 0;
  }
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "js interface hold: no JNIEnv");
    return 0;
  }
  void* global = td_jni_new_global_ref(env, instance);
  if (global == NULL) {
    td_jni_describe_exception(env);
    td_log(1, "js interface hold: NewGlobalRef failed");
    return 0;
  }
  if (!td_js_hold_append(global)) {
    td_jni_delete_global_ref(env, global);
    return 0;
  }
  return 1;
}

void td_js_interface_release_all(void) {
  void* env = td_jni_env();
  if (env == NULL) {
    // No JVM (host runs): the table still clears so a later init in
    // the same process does not see stale entries.
    g_td_js_interface_count = 0;
    return;
  }
  for (int32_t i = 0; i < g_td_js_interface_count; ++i) {
    if (g_td_js_interfaces[i] != NULL) {
      td_jni_delete_global_ref(env, g_td_js_interfaces[i]);
      g_td_js_interfaces[i] = NULL;
    }
  }
  g_td_js_interface_count = 0;
}

int32_t td_js_interface_hold_count(void) {
  return g_td_js_interface_count;
}

// Append a global ref to the JS hold table (shared by
// td_js_interface_hold and td_js_interface_wrap). Returns 1 on
// success, 0 when the table is full (the caller then owns the ref
// and must delete it).
static int td_js_hold_append(void* global) {
  if (g_td_js_interface_count >= TD_JS_INTERFACE_MAX) {
    td_log(1, "js interface hold table full (%d)", TD_JS_INTERFACE_MAX);
    return 0;
  }
  g_td_js_interfaces[g_td_js_interface_count++] = global;
  return 1;
}

// JS trampoline helpers (stage-3 W6, design §4.3): String conversion
// at the JNI boundary, called by the IR-synthesized trampolines.
// A trampoline is real compiled code (not a log stub): it converts
// each String argument, calls the Tie method by its mangled symbol,
// and converts a String result back. The conversions below are the
// only runtime pieces; the call itself is in the trampoline.
TdString* td_js_arg_string(void* env, void* jstr) {
  if (env == NULL || jstr == NULL) return NULL;
  TdString* text = td_text_from_jstr(env, jstr);
  td_jni_check_exception(env);
  return text;
}

void* td_js_result_string(void* env, const TdString* text) {
  if (env == NULL || text == NULL || text->data == NULL) return NULL;
  char* bytes = td_cstr_from_td(text);
  if (bytes == NULL) return NULL;
  void* jstr = td_jni_new_string_utf(env, bytes);
  if (td_jni_check_exception(env)) jstr = NULL;
  free(bytes);
  return jstr;
}

// Build the DEX shadow instance for a Tie bridge object (stage-3 W6,
// design §4.3): loads "<pkg>.<simple>" (the package from the running
// Activity's class, D-INT-42 suffix swap), news it with <init>(J)V
// passing the Tie handle, holds a global ref (C-8) and returns that
// global ref for addJavascriptInterface. A global ref (not a local
// one) is returned deliberately: the wrap may run outside any JNI
// frame (e.g. from an input-pump handler on the looper thread), where
// a local ref would have no frame to live in. Returns NULL on any
// failure (the caller must not pass the raw Tie handle to
// addJavascriptInterface -- it is not a Java object).
void* td_js_interface_wrap(void* handle, const TdString* simple_name) {
  const char* name =
      simple_name == NULL ? NULL : simple_name->data;
  if (handle == NULL || name == NULL || name[0] == '\0') return NULL;
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "js interface wrap: no JNIEnv");
    return NULL;
  }
  // D-INT-83: same as td_jni_load_app_class above -- the activity
  // object is td_activity_jobject() in both paths. Checking
  // g_td_activity here made every JS interface wrap fail on the
  // Activity carrier (the shadow instance was never built, so
  // addJavascriptInterface got NULL and $code$0 never ran either).
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "js interface wrap: no activity");
    return NULL;
  }
  void* activity_class = td_jni_get_object_class(env, activity);
  if (td_jni_failed(env, activity_class, "GetObjectClass (activity)"))
    return NULL;
  // Suffix swap: "<pkg>.TieDirectActivity" -> "<pkg>.<simple>".
  char suffix[256];
  size_t snlen = strlen(name);
  if (snlen + 2 > sizeof(suffix)) {
    td_log(1, "js interface wrap: class name too long");
    td_jni_delete_local_ref(env, activity_class);
    return NULL;
  }
  suffix[0] = '.';
  memcpy(suffix + 1, name, snlen + 1);
  void* cls = td_carrier_class_by_suffix(env, activity_class, suffix, 0);
  td_jni_delete_local_ref(env, activity_class);
  if (cls == NULL) return NULL;
  void* ctor = td_jni_get_method_id(env, cls, "<init>", "(J)V");
  if (td_jni_failed(env, ctor, "GetMethodID <init>(J)V")) {
    td_jni_delete_local_ref(env, cls);
    return NULL;
  }
  void* instance = td_jni_new_object_long(env, cls, ctor, (int64_t)handle);
  td_jni_delete_local_ref(env, cls);
  if (td_jni_failed(env, instance, "JS class <init>(J)V call")) return NULL;
  void* global = td_jni_new_global_ref(env, instance);
  td_jni_delete_local_ref(env, instance);
  if (global == NULL) {
    td_jni_describe_exception(env);
    td_log(1, "js interface wrap: NewGlobalRef failed");
    return NULL;
  }
  if (!td_js_hold_append(global)) {
    td_jni_delete_global_ref(env, global);
    return NULL;
  }
  td_log(0, "js interface wrapped %s", name);
  return global;
}

// Register the backend-emitted JS interface methods (stage-3 W6):
// __td_js_methods is one entry per @JavascriptInterface method
// (class, native name, JNI signature, trampoline fn_ptr); both
// symbols are weak (no table when the app has no JS methods).
// Registered one method at a time (the class load repeats per method,
// but registration runs once at startup for a handful of methods).
static void td_register_js_methods(void) {
  if (&__td_js_method_count == NULL || __td_js_methods == NULL) return;
  if (g_td_js_methods_registered) return;
  int64_t count = __td_js_method_count;
  if (count <= 0) return;
  for (int64_t i = 0; i < count; ++i) {
    const TdJsMethodEntry* e = &__td_js_methods[i];
    if (e->class_name == NULL || e->method_name == NULL ||
        e->signature == NULL || e->fn_ptr == NULL) {
      td_log(1, "js method table entry %d incomplete, skipped", (int)i);
      continue;
    }
    TdJNINativeMethod m;
    m.name = e->method_name;
    m.signature = e->signature;
    m.fn_ptr = e->fn_ptr;
    td_register_natives_for_class(e->class_name, &m, 1);
  }
  g_td_js_methods_registered = 1;
}

// android.content.Context receiver flags (API 34+; D-INT-46).
// RECEIVER_EXPORTED (2): the receiver accepts broadcasts from other
// apps and the system. RECEIVER_NOT_EXPORTED (4): only the app's own
// broadcasts. The demo uses EXPORTED: the V7 trigger is
// `adb shell am broadcast` from outside the app.
#define TD_RECEIVER_EXPORTED 2
#define TD_RECEIVER_NOT_EXPORTED 4

// Build an IntentFilter holding actions[0..count) (stage-3 W6
// helper): NewObject(IntentFilter, <init>, actions[0]) +
// addAction(actions[1..]). Returns a LOCAL ref (NULL on failure);
// the caller globalizes it. addAction is resolved lazily (only when
// count > 1); the <init> slot is the cached IntentFilter slot 7.
static void* td_build_intent_filter(void* env, const char** actions,
                                    int count) {
  if (count <= 0 || actions == NULL) return NULL;
  void* filter_class =
      td_jni_cached_class(TD_JNI_CACHE_INTENT_FILTER_INIT);
  void* filter_ctor =
      td_jni_cached_method(TD_JNI_CACHE_INTENT_FILTER_INIT);
  if (filter_class == NULL || filter_ctor == NULL) return NULL;
  void* first_jstr = td_jni_new_string_utf(env, actions[0]);
  if (first_jstr == NULL || td_jni_check_exception(env)) return NULL;
  void* filter =
      td_jni_new_object1(env, filter_class, filter_ctor, first_jstr);
  td_jni_delete_local_ref(env, first_jstr);
  if (filter == NULL || td_jni_check_exception(env)) return NULL;
  if (count > 1) {
    void* add_mid = td_jni_get_method_id(env, filter_class, "addAction",
                                         "(Ljava/lang/String;)V");
    if (td_jni_failed(env, add_mid,
                      "GetMethodID IntentFilter.addAction"))
      return NULL;
    for (int i = 1; i < count; ++i) {
      void* jstr = td_jni_new_string_utf(env, actions[i]);
      if (jstr == NULL || td_jni_check_exception(env)) return NULL;
      td_jni_call_void_method1(env, filter, add_mid, jstr);
      td_jni_delete_local_ref(env, jstr);
      if (td_jni_check_exception(env)) return NULL;
    }
  }
  return filter;
}

// Issue Context.registerReceiver(receiver, filter) on the Activity.
// D-INT-46: prefer the API 34+ 3-arg overload
// registerReceiver(BroadcastReceiver, IntentFilter, int) with
// RECEIVER_EXPORTED. The 2-arg overload throws SecurityException
// for non-system broadcasts when the app targets API 34+ ("One of
// RECEIVER_EXPORTED or RECEIVER_NOT_EXPORTED should be specified
// when a receiver isn't being registered exclusively for system
// broadcasts") -- the 13th/14th device logs' "broadcast
// registerReceiver failed" on Android 16, targetSdk 35, custom
// action com.example.permissiondemo.PING. The 3-arg overload exists
// only on API 34+, so resolve it lazily; when absent (older
// device), fall back to the cached 2-arg method, which is the
// correct form there. EXPORTED, not NOT_EXPORTED: the V7 trigger is
// `adb shell am broadcast` from outside the app, which a
// NOT_EXPORTED receiver never receives. (Exporting a receiver for
// the app's own action means any app can send that action; the
// handler only logs, which the demo accepts.)
// Returns 1 on success, 0 when the call threw / the method is missing.
// overload_out (when non-NULL) receives the overload actually used
// ("registerReceiver 3-arg (flags=2)" / "registerReceiver 2-arg") so
// the caller can log it with the action (D-INT-46: the device log must
// prove the 3-arg path was taken).
static int td_system_register_receiver(void* env, void* activity,
                                       void* receiver, void* filter,
                                       const char** overload_out) {
  void* reg_mid = td_jni_cached_method(TD_JNI_CACHE_REGISTER_RECEIVER);
  if (reg_mid == NULL) return 0;
  void* ctx_class = td_jni_cached_class(TD_JNI_CACHE_REGISTER_RECEIVER);
  void* reg3_mid = NULL;
  if (ctx_class != NULL) {
    reg3_mid = td_jni_get_method_id(
        env, ctx_class, "registerReceiver",
        "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;I)"
        "Landroid/content/Intent;");
    if (reg3_mid == NULL) td_jni_clear_exception(env);  // API < 34
  }
  if (reg3_mid != NULL) {
    td_jni_call_object_method3(env, activity, reg3_mid, receiver, filter,
                               TD_RECEIVER_EXPORTED);
    if (overload_out != NULL)
      *overload_out = "registerReceiver 3-arg (flags=2)";
  } else {
    td_jni_call_object_method2(env, activity, reg_mid, receiver, filter);
    if (overload_out != NULL) *overload_out = "registerReceiver 2-arg";
  }
  if (td_jni_check_exception_logged(env, "registerReceiver")) {
    td_log(1, "broadcast registerReceiver failed");
    return 0;
  }
  return 1;
}

// Issue Context.unregisterReceiver(receiver) on the Activity (D-INT-47:
// the method exists since API 1, so no overload fallback is needed).
// Returns 1 on success, 0 when it cannot even be attempted or threw.
static int td_system_unregister_receiver(void* env, void* activity,
                                         void* receiver) {
  void* ctx_class = td_jni_cached_class(TD_JNI_CACHE_REGISTER_RECEIVER);
  if (ctx_class == NULL) {
    td_log(1, "broadcast unregister: no Context class");
    return 0;
  }
  void* unreg_mid = td_jni_get_method_id(
      env, ctx_class, "unregisterReceiver",
      "(Landroid/content/BroadcastReceiver;)V");
  if (td_jni_failed(env, unreg_mid,
                    "GetMethodID Context.unregisterReceiver")) {
    return 0;
  }
  td_jni_call_void_method1(env, activity, unreg_mid, receiver);
  if (td_jni_check_exception_logged(env, "unregisterReceiver")) {
    td_log(1, "broadcast unregisterReceiver failed");
    return 0;
  }
  return 1;
}

int32_t td_register_receiver(void* handle, const TdString* action,
                             int32_t event_no) {
  if (handle == NULL || action == NULL || action->data == NULL) return 0;
  int64_t action_len = action->len < 0 ? 0 : action->len;
  td_log(0, "register receiver action=%.*s", (int)action_len,
         action->data);
  char* action_bytes = td_cstr_from_td(action);
  if (action_bytes == NULL) return 0;
  // 第 3 段 W6：多动作（§7.3）。重复动作在任何 JNI 工作之前失败；
  // 表满同样先失败——系统注册成功后再发现表满就无法回滚。
  void* out_h = NULL;
  int32_t out_ev = 0;
  if (td_receiver_lookup(action_bytes, &out_h, &out_ev)) {
    td_log(1, "broadcast receiver already registered for action %s",
           action_bytes);
    free(action_bytes);
    return 0;
  }
  if (td_receiver_action_count() >= TD_RECEIVER_MAX_ACTIONS) {
    td_log(1, "broadcast receiver action table full (%d)",
           TD_RECEIVER_MAX_ACTIONS);
    free(action_bytes);
    return 0;
  }
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "register receiver: no JNIEnv");
    free(action_bytes);
    return 0;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "register receiver: no activity");
    free(action_bytes);
    return 0;
  }
  // First action: create the ONE receiver instance (global ref held
  // for the activity's life, C-8). Later actions reuse it.
  int created_instance = 0;
  if (g_td_receiver_obj == NULL) {
    // Derive the carrier receiver class from the running Activity's
    // runtime class (D-INT-42; helper shared with
    // td_register_carrier_natives, D-INT-45).
    void* activity_class = td_jni_get_object_class(env, activity);
    if (td_jni_failed(env, activity_class, "GetObjectClass (activity)")) {
      free(action_bytes);
      return 0;
    }
    void* recv_class = td_carrier_receiver_class(env, activity_class, 0);
    if (recv_class == NULL) {
      free(action_bytes);
      return 0;
    }
    void* ctor = td_jni_get_method_id(env, recv_class, "<init>", "()V");
    if (td_jni_failed(env, ctor, "GetMethodID TieDirectReceiver.<init>")) {
      free(action_bytes);
      return 0;
    }
    void* receiver = td_jni_new_object0(env, recv_class, ctor);
    if (td_jni_failed(env, receiver, "TieDirectReceiver.<init> call")) {
      free(action_bytes);
      return 0;
    }
    void* fid = td_jni_get_field_id(env, recv_class, "mNativeHandle", "J");
    if (td_jni_failed(env, fid,
                      "GetFieldID TieDirectReceiver.mNativeHandle")) {
      free(action_bytes);
      return 0;
    }
    td_jni_set_long_field(env, receiver, fid, (int64_t)handle);
    if (td_jni_check_exception_logged(env, "SetLongField mNativeHandle")) {
      free(action_bytes);
      return 0;
    }
    void* global = td_jni_new_global_ref(env, receiver);
    if (global == NULL) {
      td_log(1, "register receiver: NewGlobalRef failed");
      free(action_bytes);
      return 0;
    }
    g_td_receiver_obj = global;
    created_instance = 1;
  }
  // Rebuild the filter from all registered actions + the new one (the
  // system copies the filter at registerReceiver time, so the live
  // filter must be rebuilt and re-registered on every change).
  const char* actions[TD_RECEIVER_MAX_ACTIONS + 1];
  int count = 0;
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    if (g_td_receivers[i].in_use && g_td_receivers[i].action != NULL)
      actions[count++] = g_td_receivers[i].action;
  }
  actions[count++] = action_bytes;
  void* filter = td_build_intent_filter(env, actions, count);
  if (filter == NULL) {
    if (created_instance) {
      td_jni_delete_global_ref(env, g_td_receiver_obj);
      g_td_receiver_obj = NULL;
    }
    free(action_bytes);
    return 0;
  }
  void* filter_global = td_jni_new_global_ref(env, filter);
  td_jni_delete_local_ref(env, filter);
  if (filter_global == NULL) {
    td_log(1, "register receiver: filter NewGlobalRef failed");
    if (created_instance) {
      td_jni_delete_global_ref(env, g_td_receiver_obj);
      g_td_receiver_obj = NULL;
    }
    free(action_bytes);
    return 0;
  }
  // registerReceiver takes the global ref (a global ref is a valid
  // jobject for the call, and it is the handle the runtime keeps).
  const char* overload = "";
  if (!td_system_register_receiver(env, activity, g_td_receiver_obj,
                                   filter_global, &overload)) {
    td_jni_delete_global_ref(env, filter_global);
    if (created_instance) {
      td_jni_delete_global_ref(env, g_td_receiver_obj);
      g_td_receiver_obj = NULL;
    }
    free(action_bytes);
    return 0;
  }
  // D-INT-64: the registering activity owns this system registration
  // (its Context is the one unregisterReceiver must be called on).
  // Re-registration by the same instance re-asserts the same owner;
  // a new instance after the table was cleared takes ownership.
  // D-INT-80: the owner token is the activity jobject (the Java
  // object identity), not the ANativeActivity* — the Activity path
  // has no ANativeActivity, and two instances of one process have
  // distinct jobjects either way. `activity` here is the
  // td_activity_jobject() value fetched above.
  g_td_receiver_owner = activity;
  // Only now commit: swap the live filter, record the table entry.
  if (g_td_receiver_filter_obj != NULL)
    td_jni_delete_global_ref(env, g_td_receiver_filter_obj);
  g_td_receiver_filter_obj = filter_global;
  if (!td_receiver_register(handle, event_no, action_bytes)) {
    // Unreachable in practice (duplicate + full were checked above),
    // but never leave a live system registration without a table entry.
    td_log(1, "register receiver: table commit failed for %s",
           action_bytes);
    free(action_bytes);
    return 0;
  }
  // D-INT-46: name the overload actually used, so the next device
  // log proves the 3-arg path was taken (not the 2-arg form that
  // throws on API 34+).
  td_log(0, "broadcast receiver registered %s via %s", action_bytes,
         overload);
  free(action_bytes);
  return 1;
}

// 第 3 段 W6：用户注销一个动作（§7.3，活动.注销广播接收器）。
// Unknown action -> 0 + warn, no error. The table entry is removed
// only after the system re-registration (or unregister, when no
// actions remain) succeeds, so a failed JNI call leaves the old
// registration intact and the user can retry.
int32_t td_unregister_receiver_action(void* handle,
                                      const TdString* action) {
  (void)handle;
  if (action == NULL || action->data == NULL) return 0;
  char* action_bytes = td_cstr_from_td(action);
  if (action_bytes == NULL) return 0;
  void* out_h = NULL;
  int32_t out_ev = 0;
  if (!td_receiver_lookup(action_bytes, &out_h, &out_ev)) {
    td_log(1, "broadcast unregister: action %s not registered",
           action_bytes);
    free(action_bytes);
    return 0;
  }
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "broadcast unregister: no JNIEnv");
    free(action_bytes);
    return 0;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "broadcast unregister: no activity");
    free(action_bytes);
    return 0;
  }
  // Remaining actions after dropping this one.
  const char* actions[TD_RECEIVER_MAX_ACTIONS];
  int count = 0;
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    if (!g_td_receivers[i].in_use || g_td_receivers[i].action == NULL)
      continue;
    if (strcmp(g_td_receivers[i].action, action_bytes) == 0) continue;
    actions[count++] = g_td_receivers[i].action;
  }
  if (count > 0) {
    void* filter = td_build_intent_filter(env, actions, count);
    if (filter == NULL) {
      free(action_bytes);
      return 0;
    }
    void* filter_global = td_jni_new_global_ref(env, filter);
    td_jni_delete_local_ref(env, filter);
    if (filter_global == NULL) {
      td_log(1, "broadcast unregister: filter NewGlobalRef failed");
      free(action_bytes);
      return 0;
    }
    if (!td_system_register_receiver(env, activity, g_td_receiver_obj,
                                     filter_global, NULL)) {
      td_jni_delete_global_ref(env, filter_global);
      free(action_bytes);
      return 0;
    }
    if (g_td_receiver_filter_obj != NULL)
      td_jni_delete_global_ref(env, g_td_receiver_filter_obj);
    g_td_receiver_filter_obj = filter_global;
  } else {
    // No actions left: unregister the instance itself.
    if (!td_system_unregister_receiver(env, activity, g_td_receiver_obj)) {
      free(action_bytes);
      return 0;
    }
    if (g_td_receiver_obj != NULL) {
      td_jni_delete_global_ref(env, g_td_receiver_obj);
      g_td_receiver_obj = NULL;
    }
    if (g_td_receiver_filter_obj != NULL) {
      td_jni_delete_global_ref(env, g_td_receiver_filter_obj);
      g_td_receiver_filter_obj = NULL;
    }
  }
  td_receiver_remove_action(action_bytes);
  td_log(0, "broadcast receiver unregistered %s", action_bytes);
  free(action_bytes);
  return 1;
}

// 第 3 件：发送广播（builtin 发送广播）。经当前 Activity 的
// sendBroadcast 发出指定动作的 Intent；发送前 setPackage 为应用
// 自己的包名（与 adb 命令的 -p 同款限定，不往外漏；包名取
// Context.getPackageName）。Intent 是 framework 类（boot
// classpath），FindClass 可见（D-INT-28 的限制只针对应用 DEX 类）。
// 无事件号/请求码：操作数只 [接收者, 动作]，handle 本身不用（与
// td_unregister_receiver_action 同款 (void)handle）。失败打 warn
// 日志返 0；无 JNIEnv/无 Activity 时静默返 0（host 上即此路）。
int32_t td_broadcast_send(void* handle, const TdString* action) {
  (void)handle;
  if (action == NULL || action->data == NULL) return 0;
  char* action_bytes = td_cstr_from_td(action);
  if (action_bytes == NULL) return 0;
  td_log(0, "broadcast send %s", action_bytes);
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "broadcast send: no JNIEnv");
    free(action_bytes);
    return 0;
  }
  void* activity = td_activity_jobject();
  if (activity == NULL) {
    td_log(1, "broadcast send: no activity");
    free(action_bytes);
    return 0;
  }
  void* intent_cls = td_jni_find_class(env, "android/content/Intent");
  if (td_jni_failed(env, intent_cls, "FindClass android/content/Intent")) {
    free(action_bytes);
    return 0;
  }
  void* ctor = td_jni_get_method_id(env, intent_cls, "<init>",
                                    "(Ljava/lang/String;)V");
  if (td_jni_failed(env, ctor, "GetMethodID Intent.<init>")) {
    td_jni_delete_local_ref(env, intent_cls);
    free(action_bytes);
    return 0;
  }
  void* action_jstr = td_jni_new_string_utf(env, action_bytes);
  if (action_jstr == NULL || td_jni_check_exception(env)) {
    td_log(1, "broadcast send: NewStringUTF failed");
    td_jni_delete_local_ref(env, intent_cls);
    free(action_bytes);
    return 0;
  }
  void* intent = td_jni_new_object1(env, intent_cls, ctor, action_jstr);
  td_jni_delete_local_ref(env, action_jstr);
  if (intent == NULL || td_jni_check_exception(env)) {
    td_log(1, "broadcast send: new Intent failed");
    td_jni_delete_local_ref(env, intent_cls);
    free(action_bytes);
    return 0;
  }
  // setPackage(包名）：包名取 Context.getPackageName()（Activity
  // 自身的方法）。setPackage 返回 Intent 本身；只查异常。
  void* act_cls = td_jni_get_object_class(env, activity);
  if (td_jni_failed(env, act_cls, "GetObjectClass (activity)")) {
    td_jni_delete_local_ref(env, intent);
    td_jni_delete_local_ref(env, intent_cls);
    free(action_bytes);
    return 0;
  }
  void* pkg_mid = td_jni_get_method_id(env, act_cls, "getPackageName",
                                       "()Ljava/lang/String;");
  if (td_jni_failed(env, pkg_mid, "GetMethodID getPackageName")) {
    td_jni_delete_local_ref(env, act_cls);
    td_jni_delete_local_ref(env, intent);
    td_jni_delete_local_ref(env, intent_cls);
    free(action_bytes);
    return 0;
  }
  void* pkg_jstr = td_jni_call_object_method(env, activity, pkg_mid);
  if (pkg_jstr != NULL && !td_jni_check_exception(env)) {
    void* set_pkg_mid =
        td_jni_get_method_id(env, intent_cls, "setPackage",
                             "(Ljava/lang/String;)Landroid/content/Intent;");
    if (!td_jni_failed(env, set_pkg_mid, "GetMethodID Intent.setPackage"))
      td_jni_call_object_method1(env, intent, set_pkg_mid, pkg_jstr);
    td_jni_delete_local_ref(env, pkg_jstr);
  }
  // sendBroadcast(intent)：Context 上的 void 方法。
  void* send_mid = td_jni_get_method_id(env, act_cls, "sendBroadcast",
                                        "(Landroid/content/Intent;)V");
  if (td_jni_failed(env, send_mid, "GetMethodID sendBroadcast")) {
    td_jni_delete_local_ref(env, act_cls);
    td_jni_delete_local_ref(env, intent);
    td_jni_delete_local_ref(env, intent_cls);
    free(action_bytes);
    return 0;
  }
  td_jni_call_void_method1(env, activity, send_mid, intent);
  td_jni_delete_local_ref(env, act_cls);
  td_jni_delete_local_ref(env, intent);
  td_jni_delete_local_ref(env, intent_cls);
  if (td_jni_check_exception_logged(env, "sendBroadcast")) {
    td_log(1, "broadcast send failed");
    free(action_bytes);
    return 0;
  }
  td_log(0, "broadcast send %s sent", action_bytes);
  free(action_bytes);
  return 1;
}

// Drop ALL receiver table entries (and the held global refs):
// the shared clearing path for the destroy hook and the test reset.
// The test reset does NOT unregister from the system (see
// td_runtime.h) and does NOT delete the global refs -- the fake
// environment has no real resources, same as the JS hold table below.
static void td_receiver_clear_state(void) {
  for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
    g_td_receivers[i].in_use = 0;
    g_td_receivers[i].handle = NULL;
    g_td_receivers[i].event_no = 0;
    if (g_td_receivers[i].action != NULL) {
      free(g_td_receivers[i].action);
      g_td_receivers[i].action = NULL;
    }
  }
  g_td_receiver_obj = NULL;
  g_td_receiver_filter_obj = NULL;
  g_td_receiver_owner = NULL;  // D-INT-64: ownership dies with the table
}

// D-INT-47: unregister the broadcast receiver from the system
// (Context.unregisterReceiver, via td_system_unregister_receiver --
// the method exists since API 1, so no overload fallback is needed).
// Called from the onDestroy hook when the activity is destroyed;
// idempotent, because the table is cleared on the first call, so a
// second destroy (or a destroy with no receiver at all) is a silent
// no-op and never calls unregisterReceiver. The table is cleared
// whether the call succeeded or threw (a receiver that threw is
// already gone, and destroy never runs twice); only the "cannot even
// attempt" paths (no JNIEnv/activity) return early and leave the
// state, since there is nothing to clean up with.
// D-INT-64: `activity_obj` is the jobject of the activity instance
// being destroyed. The unregister must be issued on THAT instance's
// Context, not the process-global current activity
// (td_activity_jobject()): a second entry overwrites the global, so
// the global would point at the new instance while the registration
// belongs to the old one's Context.
// D-INT-80: the parameter is the activity jobject (the Context),
// not an ANativeActivity* — the Activity path has no native
// activity struct, and the owner token is a jobject in both paths
// (see g_td_receiver_owner). NULL falls back to the current
// activity (defensive: destroy always passes an instance).
static void td_unregister_receiver(void* activity_obj) {
  if (td_receiver_action_count() == 0) return;
  void* env = td_jni_env();
  if (env == NULL) {
    td_log(1, "broadcast unregister: no JNIEnv");
    return;
  }
  if (activity_obj == NULL) activity_obj = td_activity_jobject();
  if (activity_obj == NULL) {
    td_log(1, "broadcast unregister: no activity");
    return;
  }
  void* receiver = g_td_receiver_obj;
  if (td_system_unregister_receiver(env, activity_obj, receiver)) {
    // One line per action (the D-INT-47 device log asserted this
    // shape for the single-action demo).
    for (int i = 0; i < TD_RECEIVER_MAX_ACTIONS; ++i) {
      if (g_td_receivers[i].in_use && g_td_receivers[i].action != NULL)
        td_log(0, "broadcast receiver unregistered %s",
               g_td_receivers[i].action);
    }
  }
  // The system no longer holds the receiver (or never will again):
  // drop our global refs so the TieDirectReceiver instance and the
  // filter can be collected, then clear the table.
  if (receiver != NULL) td_jni_delete_global_ref(env, receiver);
  if (g_td_receiver_filter_obj != NULL)
    td_jni_delete_global_ref(env, g_td_receiver_filter_obj);
  td_receiver_clear_state();
}

// D-INT-47: the Activity-destroy hook. The framework calls
// callbacks->onDestroy after ANativeActivity_finish (the V6 back-key
// path) and on any other destroy; the only teardown stage 2 needs
// here is the receiver unregister -- the input pump detaches its
// looper through onInputQueueDestroyed, which runs before this.
// Stage-3 W5: also release every held JS interface global ref (same
// hook as the receiver unregister, C-8).
// D-INT-80: `activity_obj` is the activity jobject (the Context),
// not an ANativeActivity* — see td_unregister_receiver.
// 前向声明（第 4 阶段 E6：桥等待者表定义在本文件后半；销毁时失败
// 该 handle 的全部桥等待者，设计稿 §6.3）。
static void td_bridge_fail_handle(void* handle);
static void td_on_destroy(void* activity_obj) {
  // D-INT-64: only unregister the receiver when the instance being
  // destroyed owns the registration. A second entry in the same
  // process leaves the first instance's receiver registered (its
  // Context owns it); the second instance's destroy must not
  // unregister it from the second instance's Context — that throws
  // IllegalArgumentException ("Receiver not registered", V19
  // second-entry log 08:36:36.513). The owner unregisters on its own
  // destroy; with no owner tracked, unregister defensively.
  if (g_td_receiver_owner == NULL || g_td_receiver_owner == activity_obj) {
    td_unregister_receiver(activity_obj);
  } else {
    td_log(0, "broadcast unregister skipped: receiver owned by another instance");
  }
  // D-INT-106：销毁的是当前活动时，清空当前活动句柄——否则二次
  // 进入后按 BACK 回到第一实例，广播仍会发往已销毁的第二实例
  // （其事件表与桥等待者未清）。清空后 td_on_broadcast 回退到
  // 接收器表里的第一实例句柄，正好是回到前台的实例。只清当前的：
  // 后台实例被系统销毁时（前台是另一实例）不动——比较用的都是
  // jobject（td_activity_jobject 与销毁参数同域）。
  if (activity_obj == td_activity_jobject()) g_td_activity_handle = NULL;
  td_js_interface_release_all();
  // 第 4 阶段 E6：销毁时该 handle 的全部桥等待者以通用码 1 失败并
  // 摘除（设计稿 §6.3；C9“永不静默挂起”——销毁也不例外）。只管桥
  // 表：权限/TTS 任务在销毁时的同样理论挂起不在本项范围。
  td_bridge_fail_handle(activity_obj);
  // S4-DBG：缎带 surface 兜底释放（surfaceDestroyed 主路径 + 本
  // 处第二道防线；幂等，仍持有的指针一律 release + 置 NULL）。
  td_dbg_release_window(0);
  td_dbg_release_window(1);
}

#ifdef __ANDROID__
// The NDK callback field takes (ANativeActivity*); the public runtime
// function takes void*, so this shim bridges the two spellings (same
// pattern as the input-queue shims above td_input_init).
static void td_on_destroy_android(ANativeActivity* activity) {
  td_on_destroy(activity != NULL ? activity->clazz : NULL);
}
#else
// Host/test build: the fake ANativeActivityCallbacks declares
// onDestroy as void (*)(void*); extract the jobject the same way
// as the Android shim (the runtime function takes the jobject).
static void td_on_destroy_host(void* activity) {
  ANativeActivity* act = (ANativeActivity*)activity;
  td_on_destroy(act != NULL ? act->clazz : NULL);
}
#endif

// Test-only: forget the activity-instance state (D-INT-80). Simulates
// a process in which no activity instance was ever installed, so a
// test can start from the pure Activity path (td_activity_init only,
// no ANativeActivity) and verify the Activity branches of
// td_activity_finish / td_activity_jobject / td_set_activity_handle.
// Follows td_test_reset_jni; never called by app code. Does NOT touch
// the input-pump queue/looper (those belong to the native path) and
// does NOT clear the receiver table (td_test_reset_receiver owns it).
void td_test_reset_activity(void) {
  g_td_activity = NULL;
  pthread_mutex_lock(&g_td_sched_lock);
  g_td_activity_jobject = NULL;  // D-75 H2: 与 init 的加锁交换同款
  pthread_mutex_unlock(&g_td_sched_lock);
  g_td_finished = 0;
  g_td_activity_handle = NULL;
}

void td_test_reset_receiver(void) {
  td_receiver_clear_state();
}

// Test-only: forget the JavaVM/JNIEnv* and the JNI cache (simulates a
// fresh process in which JNI_OnLoad never ran, i.e. the NativeActivity
// load path, D-INT-41). Follows td_test_reset_receiver. Never called
// by app code.
void td_test_reset_jni(void) {
  g_td_java_vm = NULL;
  g_td_env = NULL;
  g_td_env_attached = 0;
  g_td_jni_cache_ready = 0;
  g_td_carrier_natives_registered = 0;
  g_td_js_methods_registered = 0;  // 第 3 段 W6：与载体 guard 同步清
  pthread_mutex_lock(&g_td_sched_lock);
  g_td_ui_handler = NULL;  // D-75 H1：与缓存槽同款——fake 环境的
  // 引用无真机资源，只清指针、不删全局引用。
  pthread_mutex_unlock(&g_td_sched_lock);
  td_test_set_ui_post_fn(NULL);  // D-75 H2：替身复位回真 post。
  // 第 3 段 W5：JS 持有表同属“全新进程”语义——测试里只清表（不删
  // 全局引用；fake 环境的引用无真机资源，删与不删不影响断言）。
  for (int32_t i = 0; i < g_td_js_interface_count; ++i)
    g_td_js_interfaces[i] = NULL;
  g_td_js_interface_count = 0;
  for (int32_t n = 0; n < TD_JNI_CACHE_COUNT; ++n) {
    *kTdJniClassSlots[n] = NULL;
    *kTdJniMethodSlots[n] = NULL;
  }
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C6：协程运行时调度器（设计稿 §7、§10.1；S4-C3/S4-C9/S4-C14/
// S4-C15；D-48/D-53/D-58–D-61）。
//
// 线程池语义适配结绳 JVM_多线程.t 的 线程池 类固定池形态（D-C1：只取
// 语义对照，不搬运 JVM 形态源码——它是结绳 JVM 目标的类，方法体是 Java
// 形态，不能直接作原生运行时的线程池）：
//   提交到固定线程池运行 -> td_task_resume 投递到工作池（惰性建池，
//     大小 = 在线 CPU 数；池未建时首次投递建池，同 .t 的“空时建池”）；
//   置固定线程池大小 -> 池大小取在线 CPU 数（固定，不动态缩容；
//     .t 的“大小 <= 0 时取 availableProcessors()*2”不取——设计定死
//     在线 CPU 数）；
//   停止固定线程池所有任务 -> td_task_pool_stop（不再接受新投递，
//     存量恢复跑完后线程退出，同 ExecutorService.shutdown()）；
//   等待固定线程池执行完毕 -> td_task_pool_wait_stopped（join 全部
//     工作线程，同 shutdown + awaitTermination）。
// 缓存线程池（newCachedThreadPool，无界）不取：设计定固定池。
//
// 同步规则：任务状态与等待者链表只由一把全局锁 g_td_task_lock 保护；
// 段执行（入口函数）不持任何任务锁；队列各有队列锁；调度器表由
// g_td_sched_lock 保护。锁之间永不嵌套持锁（恢复时先放任务锁再投递），
// 故无锁序问题。帧的跨线程字段（__cancelled/__err_code/__state 等）
// 由运行时以原子写更新，入口函数以普通读读取（生成代码的读法；单字
// 对齐访问在 AArch64/x86-64 上是良性的，见 D-60）。
//
// 帧生命周期（D-60）：帧由任务对象持有；任务终态时帧连带释放——
// complete/fail 在终态转移时抄结果/错误进任务对象后释放帧；取消与
// 错误传播的提前返回路径上，帧由 td_task_resume 的跑后清理或热启动
// 调用点的 td_task_finish 释放。任务对象本身不回收（无 GC，与
// TdString/TdArray 同款；指针归 Tie 代码持有，终态后仍可查
// 是否完成/错误码）。
// ---------------------------------------------------------------------------

// ALOOPER_EVENT_INPUT 的值（looper.h：1）。宿主分支无该头文件，用常量。
#define TD_LOOPER_EVENT_INPUT 1
// UI 恢复队列挂 looper 用的 ident（输入泵用 1；恢复队列用 2）。
#define TD_UI_RESUME_LOOPER_IDENT 2
// 工作池大小夹取（在线 CPU 数；测不到时取后备值）。
#define TD_TASK_POOL_MIN_THREADS 1
#define TD_TASK_POOL_MAX_THREADS 64
#define TD_TASK_POOL_SIZE_FALLBACK 4

typedef struct TdTask TdTask;

// 一条等待关系（waiter 在 awaited 的等待者链表里）。
typedef struct TdWaiterNode {
  TdTask* waiter;
  struct TdWaiterNode* next;
} TdWaiterNode;

// 一条恢复投递（调度器队列里）。
typedef struct TdResumeNode {
  TdTask* task;
  struct TdResumeNode* next;
} TdResumeNode;

// 独立线程通道（S4-C14 (a)：每任务一线程）。随任务对象永生、不释放
// （任务对象本身不回收；通道里的互斥量/条件变量随进程存活，无
// use-after-free——见 D-60）。
typedef struct TdDedicatedChan {
  pthread_t thread;
  int started;  // 线程已起
  int exited;   // 线程已退（此后再投递即丢弃，不再入队）
  pthread_mutex_t lock;
  pthread_cond_t cond;
  TdResumeNode* head;
  TdResumeNode* tail;
} TdDedicatedChan;

// 任务对象（S4-C7 (b1)：与帧分离；任务持帧指针）。
struct TdTask {
  int32_t state;            // TdTaskState（0 pending / 1 ok / 2 failed / 3 cancelled）
  int32_t err_code;         // 失败码；取消时 TD_TASK_CANCELLED；成功时 0
  const TdString* err_msg;  // 借用指针；无错误时 NULL
  int64_t result_bits;      // 帧 __result 的原始 8 字节（complete 时抄入）
  void* frame;              // 状态机帧（终态时释放，此后 NULL）
  void (*entry)(void* frame);  // 状态机入口函数（帧) -> 空
  int32_t home_sched;       // 归属调度器编号（0 UI / 1..N 池 / >N 独立线程）
  int32_t dedicated;        // 独立线程任务（S4-C14）
  TdTask* awaiting;         // 当前登记在其等待者链表里的被等任务（无则 NULL）
  TdWaiterNode* waiters;    // 等待本任务的任务链表
  TdDedicatedChan* ded;     // 独立线程通道（仅 dedicated 任务有）
  struct TdTaskGroup* group;  // 所属任务组（第 4 阶段 C8：经 组.启动 登记；
                              // 无组时 NULL；任务只归属一个组，不改组）
  // 第 4 阶段 C9：挂起任务登记表（td_task_registry）的反向登记：任务
  // 终态时据此注销（见 td_task_terminal_locked / td_task_cancel）。
  // registry_handle 为登记句柄（权限取请求码），registered 为是否在表。
  int64_t registry_handle;
  int registry_registered;
  // 第 4 阶段 E3：桥等待者表的反向登记：任务终态时据此摘除桥条目
  // （见 E6；本项只加字段与登记时置位，终态摘除是 E6 的事）。
  int bridge_registered;
  // 挂起标志（D-62）：入口函数已 Suspend 返回、当前未在执行。由
  // td_task_run_entry 跑后清理 / td_task_finish 在入口返回后（任务
  // 仍 pending 时）置 1，由 run_entry 在调用入口前清 0；只在持
  // g_td_task_lock 时读写。取消据此决定帧的释放方式：挂起中（入口
  // 未在执行）可直接释放帧；运行中（入口在执行）不得释放、也不投递
  // 恢复，帧由入口返回路径释放（见 td_task_cancel）。
  int suspended;
};

// 任务状态与等待者链表的全局锁（段执行不持锁）。
static pthread_mutex_t g_td_task_lock = PTHREAD_MUTEX_INITIALIZER;
// 调度器表锁（UI 线程身份、工作池表、独立编号计数器、eventfd/looper 状态，
// D-75 H2 起还含 Activity 全局引用与 UI Handler 快照）。前置暂定定义在
// Activity 节，正式定义在此。
static pthread_mutex_t g_td_sched_lock = PTHREAD_MUTEX_INITIALIZER;

// 当前线程的归属编号（线程局部；工作池/独立线程入口处设置；主线程为 0
// 即未设置，走下面的 UI 线程身份判定）。
static _Thread_local int32_t g_td_thread_home = 0;

// UI 线程身份（S4-C3 (b1)：主线程即 UI 线程）。
static pthread_t g_td_ui_thread;
static int g_td_ui_thread_set = 0;
// 未知线程归属工作池时的轮询计数（须持 g_td_sched_lock）。
static int32_t g_td_pool_rr = 0;

// 帧固定前缀的读写（D-58：偏移与 T 无关）。写用原子操作（跨线程可见；
// 入口函数侧以普通读读取，见本节首注释）。
static void td_frame_set_i32(void* frame, int32_t off, int32_t v) {
  __atomic_store_n((int32_t*)((char*)frame + off), v, __ATOMIC_RELEASE);
}
static void td_frame_set_ptr(void* frame, int32_t off, void* v) {
  __atomic_store_n((void**)((char*)frame + off), v, __ATOMIC_RELEASE);
}
static void td_frame_set_u8(void* frame, int32_t off, uint8_t v) {
  __atomic_store_n((uint8_t*)((char*)frame + off), v, __ATOMIC_RELEASE);
}
static int64_t td_frame_i64(const void* frame, int32_t off) {
  return __atomic_load_n((const int64_t*)((const char*)frame + off),
                         __ATOMIC_ACQUIRE);
}

// 前向声明（调度器投递函数定义在本节后半；td_task_resume 用）。
static void td_task_ui_enqueue(TdTask* t);
static void td_task_pool_enqueue(TdTask* t, int32_t home);
static void td_task_dedicated_enqueue(TdTask* t);
// 前向声明（挂起任务登记表定义在本节后半；td_task_terminal_locked /
// td_task_cancel 在终态时注销，见第 4 阶段 C9）。
static void td_task_registry_remove_locked(int64_t handle);
// 前向声明（桥等待者表定义在本节后半；td_task_terminal_locked /
// td_task_cancel 在终态时摘除该任务的桥条目，见第 4 阶段 E6）。
static void td_bridge_remove_task_locked(TdTask* t);
// 前向声明（任务组通知函数定义在本节后半；三处终态转移点用）。
static void td_task_group_on_member_terminal_locked(
    TdTask* member, TdWaiterNode** wake);
static void td_task_append_waiters(TdWaiterNode** wake,
                                   TdWaiterNode* list);
// 前向声明（池大小函数定义在本节后半；td_task_new_impl 用）。
static int32_t td_task_pool_size_locked(void);
// 独立线程编号计数器（首个为 N+1，N = 在线 CPU 数；单调分配，不复用）。
static int32_t g_td_dedicated_next_home = 0;

// 以下 *_locked helper 须在持 g_td_task_lock 时调用。
// 从 awaited 的等待者链表里摘掉 waiter（不存在时无操作）。
static void td_task_unlink_waiter_locked(TdTask* awaited, TdTask* waiter) {
  if (awaited == NULL || waiter == NULL) return;
  TdWaiterNode** p = &awaited->waiters;
  while (*p != NULL) {
    if ((*p)->waiter == waiter) {
      TdWaiterNode* dead = *p;
      *p = dead->next;
      free(dead);
      return;
    }
    p = &(*p)->next;
  }
}

// 把 t 的等待者链表整条摘下并清掉各等待者的 awaiting 指针；返回链表头
// （调用方在锁外逐个 resume；节点由 td_resume_list 释放）。
static TdWaiterNode* td_task_take_waiters_locked(TdTask* t) {
  TdWaiterNode* list = t->waiters;
  t->waiters = NULL;
  for (TdWaiterNode* n = list; n != NULL; n = n->next)
    n->waiter->awaiting = NULL;
  return list;
}

// 逐个恢复一串等待者（锁外调；节点在此释放）。
static void td_resume_list(TdWaiterNode* list) {
  while (list != NULL) {
    TdWaiterNode* n = list;
    list = list->next;
    TdTask* w = n->waiter;
    free(n);
    td_task_resume(w);
  }
}

// 在入口函数返回后做跑后清理：任务若已终态（完成/失败/取消传播的提前
// 返回），释放仍留下的帧；挂起时帧留待下次恢复/终态。入口函数本身
// 只经此函数调用（调度器三路 + 取消后的内联回退），热启动调用点
// （生成代码直接 Call 入口）走 td_task_finish。
static void td_task_run_entry(TdTask* t) {
  if (t == NULL) return;
  void (*entry)(void*) = NULL;
  void* frame = NULL;
  pthread_mutex_lock(&g_td_task_lock);
  if (t->state != TD_TASK_STATE_PENDING) {
    // 终态任务的入口不再运行；顺手释放终态转移后仍留下的帧（见
    // D-62：取消只在挂起时直接释放帧，运行中取消的帧由入口返回路
    // 径释放；此处是陈旧恢复投递的安全网——帧在取消时未必已释放，
    // 入口此刻不在运行，故安全）。
    if (t->frame != NULL) {
      free(t->frame);
      t->frame = NULL;
    }
    pthread_mutex_unlock(&g_td_task_lock);
    return;
  }
  entry = t->entry;
  frame = t->frame;
  t->suspended = 0;  // 入口即将执行（D-62）
  pthread_mutex_unlock(&g_td_task_lock);
  if (entry == NULL || frame == NULL) return;  // 平台占位任务（C9）：无入口可跑
  entry(frame);
  pthread_mutex_lock(&g_td_task_lock);
  if (t->state != TD_TASK_STATE_PENDING) {
    // 已终态（完成/失败/取消传播的提前返回）：释放帧。
    if (t->frame != NULL) {
      free(t->frame);
      t->frame = NULL;
    }
  } else {
    // 仍 pending：入口已 Suspend 返回，当前未在执行（D-62）。
    t->suspended = 1;
  }
  pthread_mutex_unlock(&g_td_task_lock);
}

// 当前线程的归属编号（S4-C3 (a1)：以调用点当前线程为准）。须持
// g_td_sched_lock。工作池/独立线程由线程局部变量直接给出；主线程
// （UI 线程身份）给 0；未记录 UI 线程时，第一个创建任务的线程成为
// UI 线程（宿主/测试路径：首个创建即主线程）；未知线程（JNI 回调
// 线程等后台线程）归属工作池（轮询，见函数末尾与 D-60）。
static int32_t td_task_current_home_locked(void) {
  if (g_td_thread_home != 0) return g_td_thread_home;
  pthread_t self = pthread_self();
  if (g_td_ui_thread_set && pthread_equal(self, g_td_ui_thread))
    return TD_TASK_HOME_UI;
  if (!g_td_ui_thread_set) {
    g_td_ui_thread = self;
    g_td_ui_thread_set = 1;
    return TD_TASK_HOME_UI;
  }
  // 未知线程（JNI 回调线程等后台线程）：归属工作池（轮询分配）。
  // 若默认归属 UI 线程，工作池将永远 unreachable——没有任何代码先
  // 在池线程上运行，池线程也就永远创建不出池归属的任务（见 D-60）。
  // 后台线程创建的任务本就跑在后台（热启动在创建线程上），恢复回
  // 池与其执行位置一致；UI 线程的任务不受影响（主线程必先被识别）。
  int32_t pool_n = td_task_pool_size_locked();
  int32_t home = (g_td_pool_rr % pool_n) + 1;
  ++g_td_pool_rr;
  return home;
}

static void td_task_record_ui_thread(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  if (!g_td_ui_thread_set) {
    g_td_ui_thread = pthread_self();
    g_td_ui_thread_set = 1;
  }
  pthread_mutex_unlock(&g_td_sched_lock);
}

static void* td_task_new_impl(void* frame, void* entry, int dedicated) {
  TdTask* t = (TdTask*)td_alloc(sizeof(TdTask));
  if (t == NULL) td_panic_alloc(0, 0);
  memset(t, 0, sizeof(*t));
  t->state = TD_TASK_STATE_PENDING;
  t->entry = (void (*)(void*))entry;
  t->frame = frame;
  if (dedicated) {
    pthread_mutex_lock(&g_td_sched_lock);
    int32_t pool_n = td_task_pool_size_locked();
    if (g_td_dedicated_next_home <= pool_n)
      g_td_dedicated_next_home = pool_n + 1;
    t->home_sched = g_td_dedicated_next_home++;
    pthread_mutex_unlock(&g_td_sched_lock);
    t->dedicated = 1;
    t->ded = (TdDedicatedChan*)td_alloc(sizeof(TdDedicatedChan));
    if (t->ded == NULL) td_panic_alloc(0, 0);
    memset(t->ded, 0, sizeof(*t->ded));
    (void)pthread_mutex_init(&t->ded->lock, NULL);
    (void)pthread_cond_init(&t->ded->cond, NULL);
  } else {
    pthread_mutex_lock(&g_td_sched_lock);
    t->home_sched = td_task_current_home_locked();
    pthread_mutex_unlock(&g_td_sched_lock);
  }
  if (frame != NULL) {
    // 固定前缀初值（D-48/D-58）：帧刚由调用方 Alloc，尚未共享，
    // 本线程独占写；跨线程可见性由原子写保证。
    td_frame_set_i32(frame, TD_TASK_FRAME_STATE, 0);
    td_frame_set_ptr(frame, TD_TASK_FRAME_TASK, t);
    td_frame_set_i32(frame, TD_TASK_FRAME_ERR_CODE, 0);
    td_frame_set_ptr(frame, TD_TASK_FRAME_ERR_MSG, NULL);
    td_frame_set_u8(frame, TD_TASK_FRAME_CANCELLED, 0);
    td_frame_set_i32(frame, TD_TASK_FRAME_HOME_SCHED, t->home_sched);
  }
  return t;
}

void* td_task_new(void* frame, void* entry) {
  return td_task_new_impl(frame, entry, 0);
}

void* td_task_new_dedicated(void* frame, void* entry) {
  return td_task_new_impl(frame, entry, 1);
}

// 终态转移（须持 g_td_task_lock；调用方保证 t 非 NULL 且未终态）。
// 结果/错误先抄进任务对象（等待者读任务对象），再把帧 __state 置 -1
// 并释放帧；等待者链表整条摘下，由调用方在锁外恢复。
static void td_task_terminal_locked(TdTask* t, int32_t state, int32_t err_code,
                                    const TdString* err_msg,
                                    TdWaiterNode** out_waiters) {
  t->state = state;
  t->err_code = err_code;
  t->err_msg = err_msg;
  // 第 4 阶段 C9：终态时注销挂起任务登记（调用方持 g_td_task_lock；
  // 登记表与任务状态同一把锁，见 td_task_registry_*_locked）。
  if (t->registry_registered) {
    td_task_registry_remove_locked(t->registry_handle);
    t->registry_registered = 0;
  }
  // 第 4 阶段 E6：终态时摘除该任务的全部桥等待者条目
  // （bridge_registered 标志，与 registry_registered 注销同款；
  // 设计稿 §6.1。调用方持 g_td_task_lock，桥表与任务状态同一把
  // 锁，故可直接调 _locked 形态）。
  if (t->bridge_registered) {
    td_bridge_remove_task_locked(t);
  }
  if (t->frame != NULL) {
    if (state == TD_TASK_STATE_OK) {
      // __result 在帧 +48（D-58：void T 也有 8 字节槽位，故总可读 8 字节）。
      t->result_bits = td_frame_i64(t->frame, TD_TASK_FRAME_RESULT);
    } else {
      t->result_bits = 0;
    }
    td_frame_set_i32(t->frame, TD_TASK_FRAME_STATE, -1);
    if (state == TD_TASK_STATE_FAILED) {
      td_frame_set_i32(t->frame, TD_TASK_FRAME_ERR_CODE, err_code);
      td_frame_set_ptr(t->frame, TD_TASK_FRAME_ERR_MSG, (void*)err_msg);
    }
    free(t->frame);
    t->frame = NULL;
  }
  *out_waiters = td_task_take_waiters_locked(t);
  // 第 4 阶段 C8：成员终态时通知其任务组（可能完成待决的 全部完成
  // 任务，其等待者拼进同一恢复链表、由调用方在锁外恢复）。
  TdWaiterNode* group_wake = NULL;
  td_task_group_on_member_terminal_locked(t, &group_wake);
  td_task_append_waiters(out_waiters, group_wake);
}

void td_task_complete(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return;
  TdWaiterNode* wake = NULL;
  pthread_mutex_lock(&g_td_task_lock);
  if (t->state != TD_TASK_STATE_PENDING) {
    pthread_mutex_unlock(&g_td_task_lock);
    return;
  }
  td_task_terminal_locked(t, TD_TASK_STATE_OK, 0, NULL, &wake);
  pthread_mutex_unlock(&g_td_task_lock);
  td_resume_list(wake);
}

void td_task_fail(void* task, int32_t code, const TdString* msg) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return;
  TdWaiterNode* wake = NULL;
  pthread_mutex_lock(&g_td_task_lock);
  if (t->state != TD_TASK_STATE_PENDING) {
    pthread_mutex_unlock(&g_td_task_lock);
    return;
  }
  td_task_terminal_locked(t, TD_TASK_STATE_FAILED, code, msg, &wake);
  pthread_mutex_unlock(&g_td_task_lock);
  td_resume_list(wake);
}

int32_t td_task_cancel(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return 0;
  TdWaiterNode* wake = NULL;
  pthread_mutex_lock(&g_td_task_lock);
  // S4-C1 (b1)+(c1)：已终态（含已失败）或已取消时本次调用无效，返回 0。
  if (t->state != TD_TASK_STATE_PENDING) {
    pthread_mutex_unlock(&g_td_task_lock);
    return 0;
  }
  // D-62：取消立即把任务转为已取消态（挂起中被取消以已取消态完成；
  // 运行中的段不受影响——段内不检查，下一恢复点才退出）。帧的释放
  // 看入口是否在执行（suspended 标志）：挂起中（入口已 Suspend 返
  // 回、当前未在执行）直接释放帧——不投递恢复（入口的取消退出段不
  // 再运行；任务已终态，剩余代码本就不该跑）；运行中（入口在执行，
  // 帧仍被读写）不得释放、也不投递恢复，帧由入口返回路径
  // （run_entry 跑后清理 / td_task_finish）释放。旧设计“取消投递
  // 一次恢复、td_task_resume 终态分支释放帧”是错的：释放可能发生在
  // 入口仍在执行时（运行中取消的段内帧读写、热启动尾部写 __state），
  // 即 use-after-free（单测场景 F/I 覆盖）。
  t->state = TD_TASK_STATE_CANCELLED;
  t->err_code = TD_TASK_CANCELLED;
  t->err_msg = NULL;
  t->result_bits = 0;
  // 第 4 阶段 C9：取消即终态，注销挂起任务登记（同
  // td_task_terminal_locked；已注销的任务其回调到达时按查不到丢弃）。
  if (t->registry_registered) {
    td_task_registry_remove_locked(t->registry_handle);
    t->registry_registered = 0;
  }
  // 第 4 阶段 E6：取消即终态，摘除该任务的全部桥等待者条目（同款；
  // 设计稿 §6.1。取消后任务即已取消态，`等待` 它按既有语义传播
  // 取消，不再挂起）。
  if (t->bridge_registered) {
    td_bridge_remove_task_locked(t);
  }
  if (t->frame != NULL) {
    td_frame_set_u8(t->frame, TD_TASK_FRAME_CANCELLED, 1);
    td_frame_set_i32(t->frame, TD_TASK_FRAME_ERR_CODE, TD_TASK_CANCELLED);
    td_frame_set_i32(t->frame, TD_TASK_FRAME_STATE, -1);
  }
  wake = td_task_take_waiters_locked(t);
  // 第 4 阶段 C8：成员终态时通知其任务组（同 td_task_terminal_locked
  // 的组通知；取消亦可能完成待决的 全部完成 任务）。
  TdWaiterNode* group_wake = NULL;
  td_task_group_on_member_terminal_locked(t, &group_wake);
  td_task_append_waiters(&wake, group_wake);
  if (t->awaiting != NULL) {
    // 挂起中：从被等任务的等待者链表摘掉（此后完成被等任务不再唤醒）。
    td_task_unlink_waiter_locked(t->awaiting, t);
    t->awaiting = NULL;
  }
  if (t->suspended && t->frame != NULL) {
    free(t->frame);
    t->frame = NULL;
    t->suspended = 0;
  }
  pthread_mutex_unlock(&g_td_task_lock);
  td_resume_list(wake);
  return 1;
}

// 登记本体（D-48/D-53）：三入口共享。返回 int64 形态的结果值
// （非浮点入口直接返回；f32/f64 入口取低 32/64 位重解释）。
static int64_t td_await_register_impl(TdTask* awaited, TdTask* waiter) {
  if (awaited == NULL || waiter == NULL) return 0;
  if (awaited == waiter) {
    td_log(1, "task await self: ignored");
    return 0;
  }
  TdWaiterNode* wake = NULL;
  int64_t result = 0;
  pthread_mutex_lock(&g_td_task_lock);
  // waiter 已终态（运行中被取消等）：不再登记，直接回占位值；
  // 生成代码随后查帧取消/失败标志后返回。
  if (waiter->state != TD_TASK_STATE_PENDING) {
    pthread_mutex_unlock(&g_td_task_lock);
    return 0;
  }
  if (awaited->state == TD_TASK_STATE_OK) {
    // 已成功：直接回值且不登记（S4-C10 快速路径的运行时一半；
    // 另一半在生成代码的 td_task_is_done 检查）。
    result = awaited->result_bits;
    pthread_mutex_unlock(&g_td_task_lock);
    return result;
  }
  if (awaited->state == TD_TASK_STATE_FAILED ||
      awaited->state == TD_TASK_STATE_CANCELLED) {
    // 已失败/已取消：把同一错误/取消写进 waiter 帧前缀，并把 waiter
    // 转为同一终态（取消优先于失败，见 S4-C2 (a1)——awaited 已取消即
    // 走取消分支；waiter 本身已取消在函数首行已拦截）。生成代码随后
    // 查帧标志后返回；waiter 的等待者在此唤醒（恢复时再传播）。
    int cancelled = (awaited->state == TD_TASK_STATE_CANCELLED);
    if (waiter->frame != NULL) {
      if (cancelled) {
        td_frame_set_u8(waiter->frame, TD_TASK_FRAME_CANCELLED, 1);
        td_frame_set_i32(waiter->frame, TD_TASK_FRAME_ERR_CODE,
                         TD_TASK_CANCELLED);
      } else {
        td_frame_set_i32(waiter->frame, TD_TASK_FRAME_ERR_CODE,
                         awaited->err_code);
        td_frame_set_ptr(waiter->frame, TD_TASK_FRAME_ERR_MSG,
                         (void*)awaited->err_msg);
      }
      td_frame_set_i32(waiter->frame, TD_TASK_FRAME_STATE, -1);
    }
    waiter->state = cancelled ? TD_TASK_STATE_CANCELLED : TD_TASK_STATE_FAILED;
    waiter->err_code = cancelled ? TD_TASK_CANCELLED : awaited->err_code;
    waiter->err_msg = cancelled ? NULL : awaited->err_msg;
    waiter->result_bits = 0;
    wake = td_task_take_waiters_locked(waiter);
    // 第 4 阶段 C8：等待者经传播转为终态、且它是组成员时，通知其
    // 任务组（同 td_task_terminal_locked 的组通知）。
    TdWaiterNode* group_wake = NULL;
    td_task_group_on_member_terminal_locked(waiter, &group_wake);
    td_task_append_waiters(&wake, group_wake);
    pthread_mutex_unlock(&g_td_task_lock);
    td_resume_list(wake);
    return 0;
  }
  // 未决：登记（幂等——已登记在同一 awaited 上时不再重复登记）。
  if (waiter->awaiting == awaited) {
    pthread_mutex_unlock(&g_td_task_lock);
    return 0;
  }
  if (waiter->awaiting != NULL) {
    // 防御：已登记在另一任务上（正常流程走不到——恢复块重登记前必先
    // 被摘掉）；先摘掉旧登记再登新记。
    td_task_unlink_waiter_locked(waiter->awaiting, waiter);
    waiter->awaiting = NULL;
  }
  TdWaiterNode* node = (TdWaiterNode*)td_alloc(sizeof(TdWaiterNode));
  if (node == NULL) td_panic_alloc(0, 0);
  node->waiter = waiter;
  node->next = awaited->waiters;
  awaited->waiters = node;
  waiter->awaiting = awaited;
  pthread_mutex_unlock(&g_td_task_lock);
  return 0;
}

int64_t td_task_await_register(void* awaited, void* waiter) {
  return td_await_register_impl((TdTask*)awaited, (TdTask*)waiter);
}

float td_task_await_register_f32(void* awaited, void* waiter) {
  int64_t bits = td_await_register_impl((TdTask*)awaited, (TdTask*)waiter);
  float f;
  memcpy(&f, &bits, sizeof(f));  // 低 32 位即 f32 位模式（小端）
  return f;
}

double td_task_await_register_f64(void* awaited, void* waiter) {
  int64_t bits = td_await_register_impl((TdTask*)awaited, (TdTask*)waiter);
  double d;
  memcpy(&d, &bits, sizeof(d));
  return d;
}

void td_task_resume(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return;
  int32_t home;
  pthread_mutex_lock(&g_td_task_lock);
  if (t->state != TD_TASK_STATE_PENDING) {
    // 终态任务的恢复是无操作（D-62）：不释放帧——入口可能仍在执行
    // （运行中被取消），帧由入口返回路径释放；也不入队（入口不再运行，
    // 陈旧投递到 run_entry 时由其终态分支处理，帧已 NULL 即无操作）。
    pthread_mutex_unlock(&g_td_task_lock);
    return;
  }
  home = t->home_sched;
  pthread_mutex_unlock(&g_td_task_lock);
  if (home == TD_TASK_HOME_UI) {
    td_task_ui_enqueue(t);
    return;
  }
  int32_t pool_n = td_task_pool_size();
  if (home >= 1 && home <= pool_n) {
    td_task_pool_enqueue(t, home);
    return;
  }
  // home > N：独立线程（S4-C14）。home <= 0 的异常值同样走独立通道
  // 的内联回退（防御：归属编号损坏时不丢恢复）。
  td_task_dedicated_enqueue(t);
}

void td_task_finish(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return;
  pthread_mutex_lock(&g_td_task_lock);
  if (t->state != TD_TASK_STATE_PENDING) {
    if (t->frame != NULL) {
      free(t->frame);
      t->frame = NULL;
    }
  } else {
    // 仍 pending：入口已 Suspend 返回，当前未在执行（D-62）。
    t->suspended = 1;
  }
  pthread_mutex_unlock(&g_td_task_lock);
}

int32_t td_task_is_done(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return 1;  // 无任务可等，视同已决（不挂起；见 D-60）
  pthread_mutex_lock(&g_td_task_lock);
  int done = (t->state != TD_TASK_STATE_PENDING);
  pthread_mutex_unlock(&g_td_task_lock);
  return done;
}

int32_t td_task_home_sched(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return -1;
  pthread_mutex_lock(&g_td_task_lock);
  int32_t home = t->home_sched;
  pthread_mutex_unlock(&g_td_task_lock);
  return home;
}

int32_t td_task_state(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return -1;
  pthread_mutex_lock(&g_td_task_lock);
  int32_t state = (int32_t)t->state;
  pthread_mutex_unlock(&g_td_task_lock);
  return state;
}

int32_t td_task_error_code(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return 0;
  pthread_mutex_lock(&g_td_task_lock);
  int32_t code = t->err_code;
  pthread_mutex_unlock(&g_td_task_lock);
  return code;
}

const TdString* td_task_error_message(void* task) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return NULL;
  pthread_mutex_lock(&g_td_task_lock);
  const TdString* msg = t->err_msg;
  pthread_mutex_unlock(&g_td_task_lock);
  return msg;
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C9：挂起任务登记表 td_task_registry（设计稿 §9.2；决策
// S4-C6 (a) native 侧登记表；契约见 DEVIATIONS.md D-70/D-71）。
//
// 固定 32 槽数组（随进程永生、不释放，与任务对象本身不回收同款，
// 见 D-60/D-66）；只由 g_td_task_lock 保护（与任务状态同一把锁，
// 故终态转移点可直接调 _locked 形态，无锁序问题）。句柄的含义由
// 平台操作定（权限取请求码）；句柄命名空间按操作分段（D-INT-104，
// 见 DEVIATIONS.md D-77 与 td_runtime.h 的 C9/C10 块）：权限用小
// 整数请求码，TTS 用 TD_TASK_HANDLE_TTS_BASE + 朗读序号——两段永
// 不相交，表内只比较句柄，不解引用任务指针。
// ---------------------------------------------------------------------------

#define TD_TASK_REGISTRY_MAX 32

typedef struct {
  int64_t handle;
  TdTask* task;
  int in_use;
} TdTaskRegistryEntry;

static TdTaskRegistryEntry g_td_task_registry[TD_TASK_REGISTRY_MAX];

static void td_task_registry_remove_locked(int64_t handle) {
  for (int i = 0; i < TD_TASK_REGISTRY_MAX; ++i) {
    if (g_td_task_registry[i].in_use &&
        g_td_task_registry[i].handle == handle) {
      g_td_task_registry[i].in_use = 0;
      g_td_task_registry[i].task = NULL;
      return;
    }
  }
}

static TdTask* td_task_registry_lookup_locked(int64_t handle) {
  for (int i = 0; i < TD_TASK_REGISTRY_MAX; ++i) {
    if (g_td_task_registry[i].in_use &&
        g_td_task_registry[i].handle == handle)
      return g_td_task_registry[i].task;
  }
  return NULL;
}

int td_task_registry_register(int64_t handle, void* task) {
  if (task == NULL) return 0;
  TdTask* t = (TdTask*)task;
  pthread_mutex_lock(&g_td_task_lock);
  // 句柄重复时拒绝（不覆盖）：覆盖会使先登记的任务永挂起（其回调
  // 到达时查到的是后登记的任务）；调用方须使本次任务失败（见
  // td_request_permission_task），不静默挂死。同一调用点的请求码
  // 在并发执行时重复是事件形态既有的局限（待决请求表同款），见 D-71。
  if (td_task_registry_lookup_locked(handle) != NULL) {
    td_log(1, "task registry: duplicate handle %lld, rejected",
           (long long)handle);
    pthread_mutex_unlock(&g_td_task_lock);
    return 0;
  }
  for (int i = 0; i < TD_TASK_REGISTRY_MAX; ++i) {
    if (!g_td_task_registry[i].in_use) {
      g_td_task_registry[i].in_use = 1;
      g_td_task_registry[i].handle = handle;
      g_td_task_registry[i].task = t;
      t->registry_handle = handle;
      t->registry_registered = 1;
      pthread_mutex_unlock(&g_td_task_lock);
      return 1;
    }
  }
  td_log(1, "task registry full (%d entries)", TD_TASK_REGISTRY_MAX);
  pthread_mutex_unlock(&g_td_task_lock);
  return 0;
}

void* td_task_registry_lookup(int64_t handle) {
  pthread_mutex_lock(&g_td_task_lock);
  void* out = td_task_registry_lookup_locked(handle);
  pthread_mutex_unlock(&g_td_task_lock);
  return out;
}

void td_task_registry_remove(int64_t handle) {
  pthread_mutex_lock(&g_td_task_lock);
  td_task_registry_remove_locked(handle);
  pthread_mutex_unlock(&g_td_task_lock);
}

// 平台任务占位构造（与组 全部完成 任务同款形态：无帧、无入口，只承
// 载终态，供 `等待` 登记；td_task_run_entry 见 entry NULL 即返回）。
// 归属按调用点当前线程（S4-C3 (a1)，与 td_task_new 同款——
// td_task_new_impl(frame NULL, entry NULL) 即此形态，帧初值一段跳过）。
void* td_task_new_platform(void) {
  return td_task_new(NULL, NULL);
}

void td_task_complete_with_result(void* task, int64_t result_bits) {
  TdTask* t = (TdTask*)task;
  if (t == NULL) return;
  pthread_mutex_lock(&g_td_task_lock);
  // 占位任务（无帧）才由调用方给值：有帧任务的结果在
  // td_task_complete 里从帧 __result 抄入，此处设定值会被覆盖，
  // 故只在无帧时写。终态任务上设定值无意义（随后 complete 为无操作）。
  if (t->state == TD_TASK_STATE_PENDING && t->frame == NULL)
    t->result_bits = result_bits;
  pthread_mutex_unlock(&g_td_task_lock);
  td_task_complete(task);
}

int32_t td_task_on_ui_thread(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  int on_ui = g_td_ui_thread_set &&
              pthread_equal(pthread_self(), g_td_ui_thread);
  pthread_mutex_unlock(&g_td_sched_lock);
  return on_ui ? 1 : 0;
}

// ---------------------------------------------------------------------------
// 第 4 阶段 E3：事件 → 任务桥——桥等待者表（设计稿 §5.1/§5.2；决策
// S4-E3 (a)；偏差 D-E1）。
//
// 表形态照抄 td_task_registry（固定 32 槽数组，随进程永生、不释放，
// 与任务对象本身不回收同款；只由 g_td_task_lock 保护，与任务状态同
// 一把锁，故终态转移点可直接调 _locked 形态——E6 用）。键是
// (handle, event_no, filter) 三元组：handle 为活动句柄，event_no
// 为 TD_EVENT_*，filter 为广播动作（TdString*，按内容比对；其余
// 事件为空）。同一键可重复登记（S4-E5：同一事件两次调用是两个独立
// 等待者）；满表时登记失败并打日志 "bridge table full"（不覆盖、
// 不 panic——满表是运行期订阅过多，见 §5.1）。
// ---------------------------------------------------------------------------

typedef struct {
  void* handle;
  int32_t event_no;
  const TdString* filter;  // 广播动作（借用指针，不持有）；其余事件 NULL
  TdTask* task;
  int32_t result_kind;  // TdBridgeResultKind：决定 E4 完成时调 E5 的
                        // 哪个结果构造器（本项只留字段，不构造结果）
  int32_t success_event;  // 监视的成功事件号（本项 = event_no）
  int32_t fail_event;     // 监视的失败事件号（成对事件，E7 填；本项 = 0）
  int in_use;
} TdBridgeEntry;

static TdBridgeEntry g_td_bridge_table[TD_BRIDGE_TABLE_MAX];

// filter 比对（设计稿 §5.1）：两边都为空（非广播事件）时匹配；
// 一边为空时不匹配；广播动作按内容比对（td_string_eq，D-INT-103
// 的文本 == 按内容比——指针比对是错的）；空动作与 NULL 动作不匹配
// 任何广播（空串 filter 视为无动作，不与任何到来的广播匹配）。
static int td_bridge_filter_matches(const TdString* stored,
                                    const TdString* query) {
  if (stored == NULL && query == NULL) return 1;
  if (stored == NULL || query == NULL) return 0;
  if (stored->data == NULL || stored->len <= 0) return 0;
  if (query->data == NULL || query->len <= 0) return 0;
  return td_string_eq(stored, query);
}

static TdBridgeEntry* td_bridge_find_locked(void* handle, int32_t event_no,
                                            const TdString* filter) {
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    if (!g_td_bridge_table[i].in_use) continue;
    if (g_td_bridge_table[i].handle != handle) continue;
    if (g_td_bridge_table[i].event_no != event_no) continue;
    if (!td_bridge_filter_matches(g_td_bridge_table[i].filter, filter))
      continue;
    return &g_td_bridge_table[i];
  }
  return NULL;
}

static void td_bridge_remove_task_locked(TdTask* t) {
  if (t == NULL) return;
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    if (g_td_bridge_table[i].in_use && g_td_bridge_table[i].task == t) {
      g_td_bridge_table[i].in_use = 0;
      g_td_bridge_table[i].handle = NULL;
      g_td_bridge_table[i].filter = NULL;
      g_td_bridge_table[i].task = NULL;
    }
  }
  t->bridge_registered = 0;
}

int td_bridge_register(void* handle, int32_t event_no,
                       const TdString* filter, void* task,
                       int32_t result_kind, int32_t fail_event_no) {
  if (task == NULL) return 0;
  TdTask* t = (TdTask*)task;
  pthread_mutex_lock(&g_td_task_lock);
  // 重复登记是合法的（S4-E5：同一事件两次调用是两个独立等待者），
  // 故不查重复、只找空槽；满表时拒绝（不覆盖已有条目——覆盖会使先
  // 登记的任务永挂起；调用方须使本次任务失败，见 td_bridge_next_*）。
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    if (!g_td_bridge_table[i].in_use) {
      g_td_bridge_table[i].in_use = 1;
      g_td_bridge_table[i].handle = handle;
      g_td_bridge_table[i].event_no = event_no;
      g_td_bridge_table[i].filter = filter;
      g_td_bridge_table[i].task = t;
      g_td_bridge_table[i].result_kind = result_kind;
      g_td_bridge_table[i].success_event = event_no;
      g_td_bridge_table[i].fail_event = fail_event_no;
      t->bridge_registered = 1;
      pthread_mutex_unlock(&g_td_task_lock);
      return 1;
    }
  }
  td_log(1, "bridge table full (%d entries)", TD_BRIDGE_TABLE_MAX);
  pthread_mutex_unlock(&g_td_task_lock);
  return 0;
}

void* td_bridge_lookup(void* handle, int32_t event_no,
                       const TdString* filter) {
  pthread_mutex_lock(&g_td_task_lock);
  TdBridgeEntry* e = td_bridge_find_locked(handle, event_no, filter);
  void* out = e != NULL ? (void*)e->task : NULL;
  pthread_mutex_unlock(&g_td_task_lock);
  return out;
}

void td_bridge_remove_task(void* task) {
  pthread_mutex_lock(&g_td_task_lock);
  td_bridge_remove_task_locked((TdTask*)task);
  pthread_mutex_unlock(&g_td_task_lock);
}

// 第 4 阶段 E6：销毁时失败该 handle 的全部桥等待者（设计稿 §6.3；
// 决策 S4-E4 (a)；C9“永不静默挂起”——销毁也不例外）。
//
// 先持 g_td_task_lock 快照并摘除全部匹配条目（清各任务的
// bridge_registered 标志——只当该任务在表中已无其它条目，与
// td_bridge_remove_index_locked 同款核对），再在锁外逐个以通用码 1
// 失败：td_task_fail 自取 g_td_task_lock，须在锁外调。失败经终态转
// 移又会走桥摘除（条目已摘、标志已清，是无操作）。其它 handle 的
// 条目原样不动。只管桥表：权限/TTS 任务在销毁时的同样理论挂起不
// 在本项范围。handle 为 NULL 时无操作（td_on_destroy 的空活动同款）。
static void td_bridge_fail_handle(void* handle) {
  if (handle == NULL) return;
  void* tasks[TD_BRIDGE_TABLE_MAX];
  int n = 0;
  pthread_mutex_lock(&g_td_task_lock);
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    if (!g_td_bridge_table[i].in_use) continue;
    if (g_td_bridge_table[i].handle != handle) continue;
    TdTask* t = g_td_bridge_table[i].task;
    g_td_bridge_table[i].in_use = 0;
    g_td_bridge_table[i].handle = NULL;
    g_td_bridge_table[i].filter = NULL;
    g_td_bridge_table[i].task = NULL;
    if (t == NULL) continue;
    int seen = 0;
    for (int j = 0; j < n; ++j) {
      if (tasks[j] == t) { seen = 1; break; }
    }
    if (!seen) tasks[n++] = t;
  }
  for (int j = 0; j < n; ++j) {
    TdTask* t = (TdTask*)tasks[j];
    int still = 0;
    for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
      if (g_td_bridge_table[i].in_use && g_td_bridge_table[i].task == t) {
        still = 1;
        break;
      }
    }
    if (!still) t->bridge_registered = 0;
  }
  pthread_mutex_unlock(&g_td_task_lock);
  for (int j = 0; j < n; ++j) td_task_fail(tasks[j], 1, NULL);
}

void td_test_reset_bridge(void) {
  pthread_mutex_lock(&g_td_task_lock);
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    if (!g_td_bridge_table[i].in_use) continue;
    TdTask* t = g_td_bridge_table[i].task;
    g_td_bridge_table[i].in_use = 0;
    g_td_bridge_table[i].handle = NULL;
    g_td_bridge_table[i].filter = NULL;
    g_td_bridge_table[i].task = NULL;
    if (t != NULL) t->bridge_registered = 0;
  }
  pthread_mutex_unlock(&g_td_task_lock);
}

// 快照条目（完成循环用）：表下标用于摘除时核对身份（快照与摘除之间
// 该槽可能已被另一登记复用，只凭下标摘会摘错条目）。
typedef struct {
  TdTask* task;
  int32_t result_kind;
  int table_index;
  int is_fail;  // E7：本次到达的是该条目的失败事件（fail_event）
} TdBridgeSnapshot;

// 摘除快照指向的条目（调用方持 g_td_task_lock）：下标处须仍是同一
// 任务的在表条目才摘；该任务若无其它在表条目，清 bridge_registered
// （E6 终态摘除用；留 stale 标志会让终态转移多扫一次空表）。
static void td_bridge_remove_index_locked(int idx, TdTask* task) {
  if (task == NULL || idx < 0 || idx >= TD_BRIDGE_TABLE_MAX) return;
  TdBridgeEntry* e = &g_td_bridge_table[idx];
  if (!e->in_use || e->task != task) return;
  e->in_use = 0;
  e->handle = NULL;
  e->filter = NULL;
  e->task = NULL;
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    if (g_td_bridge_table[i].in_use && g_td_bridge_table[i].task == task)
      return;
  }
  task->bridge_registered = 0;
}

// 第 4 阶段 E4：事件 → 任务桥——完成点（设计稿 §5.4/§5.5；决策
// S4-E3 (a)、S4-E6 (a)；R-E2 两段分离）。
//
// td_bridge_complete(handle, event_no, pack)：完成本次事件的全部桥
// 等待者，返回完成数（成功与失败都计入——失败的等待者同样有恢复段
// 待排空，td_event_fire 凭此数条件排空）。成功事件（event_no 与条
// 目的 success_event 相等）按 result_kind 调 E5 构造器完成任务；
// 失败事件（event_no 与条目的 fail_event 相等，如网页加载失败 11，
// E7 成对事件）以失败完成任务：错误码取失败事件的错误码参数
// （pack[1]，原样透传，不映射，R-E7），错误信息取描述参数
// （pack[2]）；失败事件号为空（0）的条目只响应成功事件。成功与失
// 败到达时条目都摘除（一次性）。完成是两段分离的第一段：
// 先快照、逐个完成（调 td_task_complete_with_result / td_task_fail，
// 只入队不执行段），排空由调用点（td_event_fire）条件触发——本函数
// 内绝不排空（R-E2：排空会同步执行恢复段，恢复段里可能取消另一等
// 待者或新订阅同一事件；先全部完成、再排空，等待者列表才稳定）。
//   快照：持 g_td_task_lock 扫表，匹配 (handle, success_event 或
//     fail_event, filter) 的条目全拷进本地快照（至多 32 条，订阅顺
//     序 = 表顺序，即 FIFO，先订阅的先完成，S4-E5）；快照只读表，
//     不摘条目。同一条目成功与失败事件号相同时（本批无此情形）成
//     功优先。
//   逐个完成：对快照的每一条，先查任务状态——已终态（取消/完成/
//     失败）的跳过并摘除（§6.1 懒性防线；E6 的终态摘除是主路径）；
//     否则成功事件按 result_kind 调 E5 构造器（单字段直接位模式；
//     触摸/广播每等待者各得一份新构造的结果对象，S4-E5）完成任务，
//     失败事件以事件自带的错误码/描述失败任务，完成后摘除条目
//     （一次性）。完成数计真正到达终态的任务（完成与终态检查之间
//     的竞态取消会使 complete/fail 成为无操作，不计入）。
//   广播 filter：到来的动作取 pack[0]，按内容比对（E3 已定规则；
//     空/NULL 动作不匹配任何广播）；其余事件无 filter，query 取 NULL。
//   pack 为 NULL 时各槽为 0（td_event_fire 同款）；多于 7 槽只取前 7。
int td_bridge_complete(void* handle, int32_t event_no, void* args) {
  if (handle == NULL) return 0;
  int64_t slots[TD_EVENT_MAX_ARGS] = {0, 0, 0, 0, 0, 0, 0};
  int64_t n = 0;
  if (args != NULL) {
    const TdArray* pack = (const TdArray*)args;
    n = pack->len;
    if (n < 0) n = 0;
    if (n > TD_EVENT_MAX_ARGS) n = TD_EVENT_MAX_ARGS;
    if (n > 0) {
      const int64_t* elems = (const int64_t*)pack->elems;
      for (int64_t i = 0; i < n; ++i) slots[i] = elems[i];
    }
  }
  // 广播才有动作过滤：到来的动作是 pack[0]；其余事件的 filter 为
  // 空，query 保持 NULL（两边都空才匹配；若把按键码之类的槽值当
  // query 传，会使 filter 为空的条目误判为不匹配）。
  const TdString* query = NULL;
  if (event_no == TD_EVENT_BROADCAST && n >= 1)
    query = (const TdString*)(intptr_t)slots[0];

  TdBridgeSnapshot snap[TD_BRIDGE_TABLE_MAX];
  int snap_count = 0;
  pthread_mutex_lock(&g_td_task_lock);
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    TdBridgeEntry* e = &g_td_bridge_table[i];
    if (!e->in_use) continue;
    if (e->handle != handle) continue;
    // E7 成对事件：成功事件号或失败事件号任一匹配即快照；成功与
    // 失败同号时成功优先（本批无此情形）。
    int is_fail = 0;
    if (e->success_event == event_no) {
      is_fail = 0;
    } else if (e->fail_event != 0 && e->fail_event == event_no) {
      is_fail = 1;
    } else {
      continue;
    }
    if (!td_bridge_filter_matches(e->filter, query)) continue;
    snap[snap_count].task = e->task;
    snap[snap_count].result_kind = e->result_kind;
    snap[snap_count].table_index = i;
    snap[snap_count].is_fail = is_fail;
    ++snap_count;
  }
  pthread_mutex_unlock(&g_td_task_lock);

  int completed = 0;
  for (int i = 0; i < snap_count; ++i) {
    TdTask* t = snap[i].task;
    if (t == NULL) continue;
    if (td_task_state(t) != TD_TASK_STATE_PENDING) {
      // 已终态：跳过并摘除（§6.1 懒性防线）。
      pthread_mutex_lock(&g_td_task_lock);
      td_bridge_remove_index_locked(snap[i].table_index, t);
      pthread_mutex_unlock(&g_td_task_lock);
      continue;
    }
    if (snap[i].is_fail) {
      // E7 成对事件的失败分支：错误码取失败事件的错误码参数
      // （pack[1]，原样透传，不映射，R-E7），错误信息取描述参数
      // （pack[2]，可为 NULL——td_task_fail 接受 NULL 信息）。
      td_task_fail(t, (int32_t)slots[1],
                   (const TdString*)(intptr_t)slots[2]);
      pthread_mutex_lock(&g_td_task_lock);
      td_bridge_remove_index_locked(snap[i].table_index, t);
      pthread_mutex_unlock(&g_td_task_lock);
      if (td_task_state(t) == TD_TASK_STATE_FAILED) ++completed;
      continue;
    }
    int64_t result_bits = 0;
    switch (snap[i].result_kind) {
      case TD_BRIDGE_RESULT_INT:
        result_bits = td_bridge_result_key(slots[0]);
        break;
      case TD_BRIDGE_RESULT_TOUCH: {
        void* obj = td_bridge_result_touch(slots[0], slots[1]);
        result_bits = (int64_t)(intptr_t)obj;
        break;
      }
      case TD_BRIDGE_RESULT_BROADCAST: {
        // 结果动作/意图取事件载荷 pack[0]/pack[1]（设计稿 §3.2：
        // 动作即过滤值回显，与 filter 内容相等；意图与事件块收到
        // 的是同一份，帧内有效，D-78）。
        void* obj = td_bridge_result_broadcast(
            (const TdString*)(intptr_t)slots[0], (void*)(intptr_t)slots[1]);
        result_bits = (int64_t)(intptr_t)obj;
        break;
      }
      case TD_BRIDGE_RESULT_TEXT:
        result_bits = td_bridge_result_page(
            (const TdString*)(intptr_t)slots[0]);
        break;
      default:
        break;
    }
    td_task_complete_with_result(t, result_bits);
    pthread_mutex_lock(&g_td_task_lock);
    td_bridge_remove_index_locked(snap[i].table_index, t);
    pthread_mutex_unlock(&g_td_task_lock);
    if (td_task_state(t) == TD_TASK_STATE_OK) ++completed;
  }
  return completed;
}

// 7 个桥入口的公共登记段（设计稿 §5.2 步骤 1–2，与
// td_request_permission_task 同款顺序）：建占位任务（归属按 S4-C3
// (a1) 以调用点当前线程为准，td_task_new_platform 同款）→ 登记进
// 桥表。满表时任务立即以通用码 1 失败（C9 先例：登记失败 → 任务失
// 败，永不静默挂起），返回任务。完成路径是 E4 的事：此处不写完成逻辑。
// fail_event_no：E7 成对事件的失败事件号（本批只有网页加载一对，
// 其余入口传 0）。
static void* td_bridge_next_register(void* handle, int32_t event_no,
                                     const TdString* filter,
                                     int32_t result_kind,
                                     int32_t fail_event_no) {
  if (handle == NULL) return NULL;
  void* task = td_task_new_platform();
  if (task == NULL) return NULL;
  if (!td_bridge_register(handle, event_no, filter, task, result_kind,
                          fail_event_no)) {
    td_task_fail(task, 1, NULL);
    return task;
  }
  return task;
}

void* td_bridge_next_key_down(void* handle) {
  return td_bridge_next_register(handle, TD_EVENT_KEY_DOWN, NULL,
                                 TD_BRIDGE_RESULT_INT, 0);
}

void* td_bridge_next_key_up(void* handle) {
  return td_bridge_next_register(handle, TD_EVENT_KEY_UP, NULL,
                                 TD_BRIDGE_RESULT_INT, 0);
}

void* td_bridge_next_touch_down(void* handle) {
  return td_bridge_next_register(handle, TD_EVENT_TOUCH_DOWN, NULL,
                                 TD_BRIDGE_RESULT_TOUCH, 0);
}

void* td_bridge_next_touch_up(void* handle) {
  return td_bridge_next_register(handle, TD_EVENT_TOUCH_UP, NULL,
                                 TD_BRIDGE_RESULT_TOUCH, 0);
}

void* td_bridge_next_broadcast(void* handle, const TdString* action) {
  void* task = td_bridge_next_register(handle, TD_EVENT_BROADCAST,
                                       action, TD_BRIDGE_RESULT_BROADCAST,
                                       0);
  if (task == NULL) return NULL;
  if (td_task_state(task) != TD_TASK_STATE_PENDING) return task;
  // 设计稿 §5.2 步骤 3：查动作是否已注册接收器（td_receiver_lookup）
  // ——未注册时回调永不到达，任务立即以通用码 1 失败（与 C9“申请发
  // 不出去 → 任务失败”同款），不静默挂起；失败前先摘除刚登记的桥
  // 条目（终态摘除是 E6 的事，本项入口的失败路径须自己摘干净）。
  const char* action_text =
      (action != NULL && action->data != NULL) ? action->data : NULL;
  if (!td_receiver_lookup(action_text, NULL, NULL)) {
    td_bridge_remove_task(task);
    td_task_fail(task, 1, NULL);
  }
  return task;
}

void* td_bridge_next_page_finished(void* handle) {
  // E7 成对事件：本条目同时监视网页加载失败（11）——失败到达时
  // 任务以事件自带的错误码/描述失败（R-E7，原样透传）。
  return td_bridge_next_register(handle, TD_EVENT_PAGE_FINISHED, NULL,
                                 TD_BRIDGE_RESULT_TEXT,
                                 TD_EVENT_PAGE_ERROR);
}

void* td_bridge_next_tts_stop(void* handle) {
  // 第 4 阶段 B1-3（S4-B1-2 (c)）：语音朗读停止的桥入口——以
  // (handle, 19, filter=NULL) 登记，单字段事件直接返话语编号文本
  // （TD_BRIDGE_RESULT_TEXT，复用 td_bridge_result_page 的位模式
  // 直返）；无失败事件（fail_event = 0，只响应成功事件）；完成
  // 路径是 E4 的事：本函数内不写完成逻辑（完成由 td_on_tts_stop
  // 经 td_event_fire → td_bridge_complete 触发）。
  return td_bridge_next_register(handle, TD_EVENT_TTS_STOPPED, NULL,
                                 TD_BRIDGE_RESULT_TEXT, 0);
}

// ---------------------------------------------------------------------------
// 第 4 阶段 E5：事件 → 任务桥——结果构造（设计稿 §3.2/§5.3；决策
// S4-E1 (a)；布局冻结契约见 DEVIATIONS.md D-78）。
//
// 每事件一个构造器，照 td_permission_result_new 先例（D-69）：按已知
// 布局常量构造结果对象（虚表 @0、字段按声明顺序排布，对象永生、虚表
// NULL）。单字段事件（按键、网页加载）不构造对象：结果直接以 int64
// 位模式返回，由完成点经 td_task_complete_with_result 完成（与
// td_task_dispatch_permission_result 同款）。
// ---------------------------------------------------------------------------

// 按键：单字段事件，不构造对象——结果位模式即按键码本身。
int64_t td_bridge_result_key(int64_t code) { return code; }

void* td_bridge_result_touch(int64_t x, int64_t y) {
  // D-INT-105：整数 是 I32（4 字节），编译器布局为 x @8、y @12、对象
  // 大小 16；按 int32 写。入参仍为 int64_t（事件 pack 槽的位宽），截断
  // 须显式（坐标来自 Android 触摸事件，int32 足够；超范围值截断，见
  // D-78 布局冻结契约）。旧实现按 int64 写 @8/@16，y 落到编译器不读
  // 的 @16，#12 读到 x 的高 32 位、恒为 0。
  int32_t xi = (int32_t)x;
  int32_t yi = (int32_t)y;
  char* obj = (char*)td_alloc(TD_TOUCH_RESULT_SIZE);
  if (obj == NULL) td_panic_alloc(0, 0);
  memset(obj, 0, TD_TOUCH_RESULT_SIZE);
  memcpy(obj + TD_TOUCH_RESULT_X_OFF, &xi, sizeof(xi));
  memcpy(obj + TD_TOUCH_RESULT_Y_OFF, &yi, sizeof(yi));
  // V-E2 精确坐标的判定依据：等待者将收到的坐标（与 dispatch touch 行
  // 交叉核对，±20px 内算一致）。
  td_log(0, "bridge touch result x=%d y=%d", (int)xi, (int)yi);
  return obj;
}

void* td_bridge_result_broadcast(const TdString* action, void* intent) {
  char* obj = (char*)td_alloc(TD_BROADCAST_RESULT_SIZE);
  if (obj == NULL) td_panic_alloc(0, 0);
  memset(obj, 0, TD_BROADCAST_RESULT_SIZE);
  memcpy(obj + TD_BROADCAST_RESULT_ACTION_OFF, &action, sizeof(action));
  memcpy(obj + TD_BROADCAST_RESULT_INTENT_OFF, &intent, sizeof(intent));
  return obj;
}

// 网页加载完毕：单字段事件，不构造对象——结果位模式即网址（文本）指针。
int64_t td_bridge_result_page(const TdString* url) {
  return (int64_t)(intptr_t)url;
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C8：任务组（设计稿 §3.3、§12 C8 行；决策 S4-C4 (a)、
// S4-C12 (a1)+(b1)；契约见 DEVIATIONS.md D-66）。
//
// 组状态存在运行时侧的组注册表里（键为 Tie 任务组 对象指针，只比较、
// 不解引用；注册表项与成员数组随进程永生、不释放，与任务对象本身
// 不回收同款——见本节首注释）。组对象离开 Tie 作用域时无任何释放
// 动作（语言无析构/终结器）：未完成的成员继续运行，想停须显式
// 取消全部 或 等待 全部完成（设计稿 §3.3 写死）。
//
// 同步：组注册表与成员终态通知只由 g_td_task_lock 保护（与任务状态
// 与等待者链表同一把锁）；成员终态的三个转移点（complete/fail 的
// td_task_terminal_locked、td_task_cancel、td_task_await_register
// 的等待者传播路径）都在持锁时调 td_task_group_on_member_terminal_locked。
// ---------------------------------------------------------------------------

// 一组跟踪状态（注册表项）。
struct TdTaskGroup {
  void* tie_obj;             // Tie 任务组 对象指针（注册表键）
  TdTask** members;          // 启动登记的成员（只增不减；任务对象不回收）
  size_t member_count;
  size_t member_cap;
  // 首个非成功结果（按完成顺序第一个，S4-C4 (a)；0 = 尚无）：
  // TD_TASK_STATE_FAILED(2) 或 TD_TASK_STATE_CANCELLED(3)。
  int32_t first_outcome;
  int32_t first_err_code;    // 失败码（取消时 TD_TASK_CANCELLED）
  const TdString* first_err_msg;  // 借用指针
  TdTask** waiters;          // 待决的 全部完成 任务（每调一次一个）
  size_t waiter_count;
  size_t waiter_cap;
  struct TdTaskGroup* next;  // 注册表链表
};

// 组注册表（只在持 g_td_task_lock 时读写）。
static struct TdTaskGroup* g_td_task_groups = NULL;

// 把 waiter 链表拼到 *wake 尾部（调用方在锁外恢复；节点由
// td_resume_list 释放）。
static void td_task_append_waiters(TdWaiterNode** wake,
                                   TdWaiterNode* list) {
  if (list == NULL) return;
  if (*wake == NULL) {
    *wake = list;
    return;
  }
  TdWaiterNode* tail = *wake;
  while (tail->next != NULL) tail = tail->next;
  tail->next = list;
}

// 往动态数组里追加一个任务指针（调用方持 g_td_task_lock）。
static void td_task_group_push_task(TdTask*** arr, size_t* count,
                                    size_t* cap, TdTask* t) {
  if (*count == *cap) {
    size_t ncap = (*cap == 0) ? 4 : (*cap * 2);
    TdTask** n = (TdTask**)td_alloc((int64_t)(ncap * sizeof(TdTask*)));
    if (n == NULL) td_panic_alloc(0, 0);
    if (*arr != NULL) {
      memcpy(n, *arr, *count * sizeof(TdTask*));
      free(*arr);
    }
    *arr = n;
    *cap = ncap;
  }
  (*arr)[(*count)++] = t;
}

// 按 Tie 对象指针找组（调用方持 g_td_task_lock；无则 NULL，不建）。
static struct TdTaskGroup* td_task_group_find_locked(void* tie_obj) {
  for (struct TdTaskGroup* g = g_td_task_groups; g != NULL; g = g->next)
    if (g->tie_obj == tie_obj) return g;
  return NULL;
}

// 按 Tie 对象指针找组，无则建（调用方持 g_td_task_lock）。
static struct TdTaskGroup* td_task_group_find_or_create_locked(
    void* tie_obj) {
  struct TdTaskGroup* g = td_task_group_find_locked(tie_obj);
  if (g != NULL) return g;
  g = (struct TdTaskGroup*)td_alloc(sizeof(struct TdTaskGroup));
  if (g == NULL) td_panic_alloc(0, 0);
  memset(g, 0, sizeof(*g));
  g->tie_obj = tie_obj;
  g->next = g_td_task_groups;
  g_td_task_groups = g;
  return g;
}

// 成员任务终态时的组通知（须持 g_td_task_lock；member 已终态）。
//   - 失败/取消时，若组尚无首个非成功结果，按完成顺序记下它
//     （S4-C4：首个失败按完成顺序第一个；失败与取消之间同样以先
//     到达者为准，见 D-66）；
//   - 全部成员终态时，按记下的首个结果完成全部待决的 全部完成
//     任务（无失败/取消即成功），其等待者拼进 *wake、由调用方在
//     锁外恢复；已终态（用户直接取消等）的待决任务跳过并摘掉。
//     全部完成 任务是一次性的，完成后待决表清空。
//   - 本函数在 td_task_terminal_locked 内调用时，待决的 全部完成
//     任务经 td_task_terminal_locked 转移（其 group 为 NULL，不递归）。
static void td_task_group_on_member_terminal_locked(
    TdTask* member, TdWaiterNode** wake) {
  struct TdTaskGroup* g = member->group;
  if (g == NULL) return;
  if (g->first_outcome == 0 && member->state != TD_TASK_STATE_OK) {
    g->first_outcome = member->state;  // FAILED(2) 或 CANCELLED(3)
    g->first_err_code = member->err_code;
    g->first_err_msg = member->err_msg;
  }
  for (size_t i = 0; i < g->member_count; ++i)
    if (g->members[i]->state == TD_TASK_STATE_PENDING) return;
  // 全部成员终态：完成待决的 全部完成 任务。
  for (size_t i = 0; i < g->waiter_count; ++i) {
    TdTask* w = g->waiters[i];
    if (w->state != TD_TASK_STATE_PENDING) continue;  // 已终态：跳过并摘掉
    TdWaiterNode* w2 = NULL;
    if (g->first_outcome == TD_TASK_STATE_FAILED) {
      td_task_terminal_locked(w, TD_TASK_STATE_FAILED, g->first_err_code,
                              g->first_err_msg, &w2);
    } else if (g->first_outcome == TD_TASK_STATE_CANCELLED) {
      td_task_terminal_locked(w, TD_TASK_STATE_CANCELLED,
                              TD_TASK_CANCELLED, NULL, &w2);
    } else {
      td_task_terminal_locked(w, TD_TASK_STATE_OK, 0, NULL, &w2);
    }
    td_task_append_waiters(wake, w2);
  }
  g->waiter_count = 0;
}

// 全部完成 任务的内部构造：无帧、无入口的状态占位任务（与 C9 平台
// 任务同款形态——frame/entry 为 NULL 的任务只承载终态，供等待者登记，
// 本身永不执行入口函数；td_task_run_entry 见 entry NULL 即返回）。
// 归属按调用点当前线程（S4-C3 (a1)，与 td_task_new 同款）。
static void* td_task_group_all_done_task_new(void) {
  TdTask* t = (TdTask*)td_alloc(sizeof(TdTask));
  if (t == NULL) td_panic_alloc(0, 0);
  memset(t, 0, sizeof(*t));
  t->state = TD_TASK_STATE_PENDING;
  t->entry = NULL;
  t->frame = NULL;
  pthread_mutex_lock(&g_td_sched_lock);
  t->home_sched = td_task_current_home_locked();
  pthread_mutex_unlock(&g_td_sched_lock);
  return t;
}

void td_task_group_start(void* group, void* task) {
  if (group == NULL || task == NULL) return;
  TdTask* t = (TdTask*)task;
  TdWaiterNode* wake = NULL;
  pthread_mutex_lock(&g_td_task_lock);
  struct TdTaskGroup* g = td_task_group_find_locked(group);
  if (t->group != NULL) {
    // 已有所属组：同一组内重复登记是无操作；跨组登记忽略并打日志
    // （S4-C12 (b1)：任务只归属启动它的组，不事后改组）。
    if (t->group != g)
      td_log(1, "task group: task already in another group, ignored");
    pthread_mutex_unlock(&g_td_task_lock);
    return;
  }
  if (g == NULL) g = td_task_group_find_or_create_locked(group);
  t->group = g;
  td_task_group_push_task(&g->members, &g->member_count, &g->member_cap,
                          t);
  // 已终态的成员（热启动第 0 段内已完成）：按登记顺序记首个结果，
  // 并可能立即完成待决的 全部完成 任务。
  if (t->state != TD_TASK_STATE_PENDING)
    td_task_group_on_member_terminal_locked(t, &wake);
  pthread_mutex_unlock(&g_td_task_lock);
  td_resume_list(wake);
}

void* td_task_group_all_done(void* group) {
  if (group == NULL) return NULL;
  // 先建任务（只取调度器锁，不持任务锁——两锁永不嵌套，见本节首注释）。
  void* out = td_task_group_all_done_task_new();
  TdTask* task = (TdTask*)out;
  TdWaiterNode* wake = NULL;
  pthread_mutex_lock(&g_td_task_lock);
  struct TdTaskGroup* g = td_task_group_find_or_create_locked(group);
  td_task_group_push_task(&g->waiters, &g->waiter_count, &g->waiter_cap,
                          task);
  // 成员已全部终态（含空组）时立即按首个结果完成本任务，否则
  // `等待` 它会先挂起再恢复，多一次往返。
  int all_done = 1;
  for (size_t i = 0; i < g->member_count; ++i)
    if (g->members[i]->state == TD_TASK_STATE_PENDING) {
      all_done = 0;
      break;
    }
  if (all_done) {
    // 从待决表摘掉本任务（本函数内直接完成，不走成员通知路径）。
    --g->waiter_count;
    TdWaiterNode* w2 = NULL;
    if (g->first_outcome == TD_TASK_STATE_FAILED) {
      td_task_terminal_locked(task, TD_TASK_STATE_FAILED,
                              g->first_err_code, g->first_err_msg, &w2);
    } else if (g->first_outcome == TD_TASK_STATE_CANCELLED) {
      td_task_terminal_locked(task, TD_TASK_STATE_CANCELLED,
                              TD_TASK_CANCELLED, NULL, &w2);
    } else {
      td_task_terminal_locked(task, TD_TASK_STATE_OK, 0, NULL, &w2);
    }
    td_task_append_waiters(&wake, w2);
  }
  pthread_mutex_unlock(&g_td_task_lock);
  td_resume_list(wake);
  return out;
}

void td_task_group_cancel_all(void* group) {
  if (group == NULL) return;
  pthread_mutex_lock(&g_td_task_lock);
  struct TdTaskGroup* g = td_task_group_find_locked(group);
  if (g == NULL || g->member_count == 0) {
    pthread_mutex_unlock(&g_td_task_lock);
    return;
  }
  // 快照成员指针（成员只增不减、任务对象不回收，快照稳定），锁外
  // 逐个取消——td_task_cancel 内会触发组通知（取同一把锁），故不
  // 能持锁调它。
  size_t n = g->member_count;
  TdTask** members = (TdTask**)td_alloc((int64_t)(n * sizeof(TdTask*)));
  if (members == NULL) td_panic_alloc(0, 0);
  memcpy(members, g->members, n * sizeof(TdTask*));
  pthread_mutex_unlock(&g_td_task_lock);
  // 逐个取消（S4-C12 (a1)：只置标志即返回，不等待成员完成——
  // td_task_cancel 本身是同步置标志 + 终态转移，不等段执行/恢复；
  // 运行中段跑完当前段才停，等待者只在恢复点感知，见 D-66）。
  for (size_t i = 0; i < n; ++i) td_task_cancel(members[i]);
  free(members);
}

// ---------------------------------------------------------------------------
// 工作线程池（固定大小 = 在线 CPU 数；语义见本节首注释的 .t 对照）。
// ---------------------------------------------------------------------------

typedef struct {
  pthread_t thread;
  int started;  // 线程已起
  int stop;     // 停池：排空存量后退出
  pthread_mutex_t lock;
  pthread_cond_t cond;
  TdResumeNode* head;
  TdResumeNode* tail;
} TdPoolWorker;

static TdPoolWorker* g_td_pool_workers = NULL;  // N 项，惰性分配
static int32_t g_td_pool_size = 0;              // 0 = 未算过
static int32_t g_td_pool_live = 0;              // 存活工作线程数
static int g_td_pool_stopped = 0;               // 停池后不再接受投递

// 池大小（须持 g_td_sched_lock；首次调用时算出并缓存）。
static int32_t td_task_pool_size_locked(void) {
  if (g_td_pool_size <= 0) {
    long n = sysconf(_SC_NPROCESSORS_ONLN);
    if (n < TD_TASK_POOL_MIN_THREADS) n = TD_TASK_POOL_SIZE_FALLBACK;
    if (n > TD_TASK_POOL_MAX_THREADS) n = TD_TASK_POOL_MAX_THREADS;
    g_td_pool_size = (int32_t)n;
  }
  return g_td_pool_size;
}

int32_t td_task_pool_size(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  int32_t n = td_task_pool_size_locked();
  pthread_mutex_unlock(&g_td_sched_lock);
  return n;
}

int32_t td_task_pool_live_workers(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  int32_t n = g_td_pool_live;
  pthread_mutex_unlock(&g_td_sched_lock);
  return n;
}

static void* td_pool_worker_main(void* arg) {
  intptr_t idx = (intptr_t)arg;
  // 线程局部归属：本线程创建的任务归属本线程（S4-C3 (a1)）。
  g_td_thread_home = (int32_t)idx + 1;
  TdPoolWorker* w = &g_td_pool_workers[idx];
  for (;;) {
    pthread_mutex_lock(&w->lock);
    while (w->head == NULL && !w->stop)
      pthread_cond_wait(&w->cond, &w->lock);
    if (w->head == NULL && w->stop) {
      // 停池：存量已排空，退出（shutdown 语义）。
      pthread_mutex_unlock(&w->lock);
      break;
    }
    TdResumeNode* node = w->head;
    w->head = node->next;
    if (w->head == NULL) w->tail = NULL;
    pthread_mutex_unlock(&w->lock);
    TdTask* task = node->task;
    free(node);
    td_task_run_entry(task);
  }
  // 退出前 detach（§7.5：已 attach 的线程退出不 detach 会泄漏；
  // 未调过 JNI 的线程上 detach 是无操作——只 detach 本线程 attach 过的）。
  td_jni_detach_current_thread();
  pthread_mutex_lock(&g_td_sched_lock);
  --g_td_pool_live;
  pthread_mutex_unlock(&g_td_sched_lock);
  return NULL;
}

// 惰性建池（首次投递时）。返回 1 表池可用，0 表池已停（调用方改走内联执行）。
static int td_pool_ensure_started(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  if (g_td_pool_stopped) {
    pthread_mutex_unlock(&g_td_sched_lock);
    return 0;
  }
  if (g_td_pool_workers != NULL) {
    pthread_mutex_unlock(&g_td_sched_lock);
    return 1;
  }
  int32_t n = td_task_pool_size_locked();
  TdPoolWorker* workers = (TdPoolWorker*)calloc((size_t)n, sizeof(TdPoolWorker));
  if (workers == NULL) {
    pthread_mutex_unlock(&g_td_sched_lock);
    td_panic_alloc(0, 0);
  }
  g_td_pool_workers = workers;
  for (int32_t i = 0; i < n; ++i) {
    (void)pthread_mutex_init(&workers[i].lock, NULL);
    (void)pthread_cond_init(&workers[i].cond, NULL);
  }
  // 先发布表、再起线程（线程一启动就可能读自己的 worker 项）。
  for (int32_t i = 0; i < n; ++i) {
    int rc = pthread_create(&workers[i].thread, NULL, td_pool_worker_main,
                            (void*)(intptr_t)i);
    if (rc != 0) {
      // 部分启动失败：已起的线程继续服务（池降级）；未起的槽位永不投递
      // （投递时查 started，未起即内联执行，见 td_task_pool_enqueue）。
      td_log(1, "task pool: worker %d failed to start (%d)", (int)i, rc);
      continue;
    }
    workers[i].started = 1;
    ++g_td_pool_live;
  }
  pthread_mutex_unlock(&g_td_sched_lock);
  return 1;
}

static void td_task_pool_enqueue(TdTask* t, int32_t home) {
  int32_t idx = home - 1;
  if (!td_pool_ensure_started()) {
    // 池已停：内联执行（不复活池；停是关停路径，正常运行期不停池）。
    td_task_run_entry(t);
    return;
  }
  // sched 锁持满整个入队：worker 表只在 sched 锁下释放（停池 join 后），
  // 故 w 指针在入队期间有效。
  pthread_mutex_lock(&g_td_sched_lock);
  int started = (g_td_pool_workers != NULL && idx >= 0 &&
                 idx < g_td_pool_size && g_td_pool_workers[idx].started);
  if (!started) {
    pthread_mutex_unlock(&g_td_sched_lock);
    td_task_run_entry(t);  // 槽位未起（创建失败）：内联执行
    return;
  }
  TdPoolWorker* w = &g_td_pool_workers[idx];
  TdResumeNode* node = (TdResumeNode*)td_alloc(sizeof(TdResumeNode));
  if (node == NULL) {
    pthread_mutex_unlock(&g_td_sched_lock);
    td_panic_alloc(0, 0);
  }
  node->task = t;
  node->next = NULL;
  pthread_mutex_lock(&w->lock);
  if (w->tail != NULL) w->tail->next = node; else w->head = node;
  w->tail = node;
  pthread_cond_signal(&w->cond);
  pthread_mutex_unlock(&w->lock);
  pthread_mutex_unlock(&g_td_sched_lock);
}

void td_task_pool_stop(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  if (g_td_pool_workers == NULL) {
    g_td_pool_stopped = 1;
    pthread_mutex_unlock(&g_td_sched_lock);
    return;
  }
  g_td_pool_stopped = 1;
  int32_t n = g_td_pool_size;
  pthread_mutex_unlock(&g_td_sched_lock);
  for (int32_t i = 0; i < n; ++i) {
    TdPoolWorker* w = &g_td_pool_workers[i];
    if (!w->started) continue;
    pthread_mutex_lock(&w->lock);
    w->stop = 1;
    pthread_cond_broadcast(&w->cond);
    pthread_mutex_unlock(&w->lock);
  }
}

void td_task_pool_wait_stopped(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  TdPoolWorker* workers = g_td_pool_workers;
  int32_t n = g_td_pool_size;
  pthread_mutex_unlock(&g_td_sched_lock);
  if (workers == NULL) return;
  for (int32_t i = 0; i < n; ++i) {
    pthread_mutex_lock(&g_td_sched_lock);
    int started = workers[i].started;
    pthread_mutex_unlock(&g_td_sched_lock);
    if (!started) continue;
    pthread_join(workers[i].thread, NULL);
    pthread_mutex_lock(&g_td_sched_lock);
    workers[i].started = 0;
    pthread_mutex_unlock(&g_td_sched_lock);
  }
}

// ---------------------------------------------------------------------------
// 独立线程（S4-C14 (a)：每任务一线程、用完即回收；恢复投递回该线程）。
// 通道随任务对象永生（见 TdDedicatedChan 注释），故线程退出与投递
// 之间无记录释放竞态；线程退出只标 exited + 排空残留节点。
// ---------------------------------------------------------------------------

static int32_t g_td_dedicated_live = 0;  // 存活独立线程数（原子增减）

int32_t td_task_dedicated_live_count(void) {
  return __atomic_load_n(&g_td_dedicated_live, __ATOMIC_ACQUIRE);
}

static void* td_dedicated_main(void* arg) {
  TdTask* t = (TdTask*)arg;
  g_td_thread_home = t->home_sched;  // 线程局部：本线程创建的任务归属此线程
  TdDedicatedChan* chan = t->ded;
  __atomic_add_fetch(&g_td_dedicated_live, 1, __ATOMIC_RELAXED);
  for (;;) {
    pthread_mutex_lock(&chan->lock);
    while (chan->head == NULL)
      pthread_cond_wait(&chan->cond, &chan->lock);
    TdResumeNode* node = chan->head;
    chan->head = node->next;
    if (chan->head == NULL) chan->tail = NULL;
    pthread_mutex_unlock(&chan->lock);
    TdTask* task = node->task;
    free(node);
    td_task_run_entry(task);
    if (td_task_is_done(task)) break;  // 任务终态 -> 线程回收
  }
  // 用完即回收：排空残留恢复（终态任务的无操作恢复），标退出，detach JNI。
  pthread_mutex_lock(&chan->lock);
  chan->exited = 1;
  TdResumeNode* left = chan->head;
  chan->head = NULL;
  chan->tail = NULL;
  pthread_mutex_unlock(&chan->lock);
  while (left != NULL) {
    TdResumeNode* n = left;
    left = left->next;
    free(n);
  }
  td_jni_detach_current_thread();
  __atomic_sub_fetch(&g_td_dedicated_live, 1, __ATOMIC_RELAXED);
  return NULL;
}

static void td_task_dedicated_enqueue(TdTask* t) {
  TdDedicatedChan* chan = t->ded;
  if (chan == NULL) {
    // 无通道（归属编号损坏或非 dedicated 任务误入）：内联执行，不丢恢复。
    td_task_run_entry(t);
    return;
  }
  pthread_mutex_lock(&g_td_task_lock);
  int spawn = !chan->started;
  if (spawn) chan->started = 1;
  pthread_mutex_unlock(&g_td_task_lock);
  if (spawn) {
    // 首次恢复时起线程（热启动已在调用线程跑完第 0 段；任务若在热启动
    // 已完成则根本不会走到恢复，故此处起线程必有段可跑）。
    int rc = pthread_create(&chan->thread, NULL, td_dedicated_main, (void*)t);
    if (rc != 0) {
      td_log(1, "task dedicated: thread create failed (%d), running inline",
             rc);
      pthread_mutex_lock(&g_td_task_lock);
      chan->started = 0;
      pthread_mutex_unlock(&g_td_task_lock);
      td_task_run_entry(t);
      return;
    }
    (void)pthread_detach(chan->thread);  // 用完即回收，无 join
  }
  TdResumeNode* node = (TdResumeNode*)td_alloc(sizeof(TdResumeNode));
  if (node == NULL) td_panic_alloc(0, 0);
  node->task = t;
  node->next = NULL;
  pthread_mutex_lock(&chan->lock);
  if (chan->exited) {
    // 线程已退：任务已终态，本恢复是无操作；节点直接丢弃（不入队）。
    pthread_mutex_unlock(&chan->lock);
    free(node);
    return;
  }
  if (chan->tail != NULL) chan->tail->next = node; else chan->head = node;
  chan->tail = node;
  pthread_cond_signal(&chan->cond);
  pthread_mutex_unlock(&chan->lock);
}

// ---------------------------------------------------------------------------
// UI 恢复投递（S4-C15 (a)：复用 ALooper + 新增恢复队列 + eventfd 唤醒）。
//
// 恢复队列挂 UI 线程的 looper（输入泵的同一 looper；td_on_input_queue_
// created 时挂接，td_task_resume 在 UI 线程首次恢复时若尚未挂接也试挂）。
// td_task_resume 入队后写 eventfd 唤醒 looper；looper 回调排空队列，
// 在 looper 线程（UI 线程）上执行各任务的入口函数。不另起泵线程。
//
// 已知局限（Activity 载体路径）：Activity 载体没有 NativeActivity 的
// 输入队列、主线程也没有预备好的 native looper（Java Looper 不产生
// ALooper），故该路径上仍无 looper 可挂——eventfd 档只留给
// NativeActivity。D-75 H2 起 Activity 路径的唤醒改走 Handler.post
// （td_task_ui_wake 第一档；Handler 在 td_activity_init 内建）。
// Handler 未建（无 JVM 或创建失败降级）时仍是旧行为：恢复只入队不
// 唤醒，须由宿主显式调 td_task_drain_ui_resumes() 排空。宿主
// （无 libandroid）同款：无 Handler、无 looper，测试显式排空。
// D-75 H3 起入队/排空遵守设计 §6.3 合并协议（g_td_ui_wake_pending
// 标志，见下）；tick 入口见 td_on_ui_resume（设计 §6.5/§6.6）。
// ---------------------------------------------------------------------------

static pthread_mutex_t g_td_ui_queue_lock = PTHREAD_MUTEX_INITIALIZER;
static TdResumeNode* g_td_ui_queue_head = NULL;
static TdResumeNode* g_td_ui_queue_tail = NULL;
// D-75 H3: 合并协议标志（设计 §6.3）——有待唤醒在途时为 1。由
// g_td_ui_queue_lock 保护（与队列同一把锁）。入队时 0→1 才 post；
// 排空收尾持锁确认队空才清 0。旧 eventfd 路径不参与本协议（见
// td_task_ui_enqueue 末尾的回退调用：Handler 未建时每次入队都写
// eventfd）。td_test_reset_tasks 复位时清 0（测试隔离）。
static int g_td_ui_wake_pending = 0;
static int g_td_ui_eventfd = -1;
static void* g_td_ui_looper = NULL;  // ALooper*（eventfd 已挂到的 looper）

// D-75 H3: 返回本次取走并执行的恢复节点数（陈旧投递也计——节点已
// 从队列取走，run_entry 见终态即返回；tick 日志计的是 drained 节
// 点数，不是完成数）。旧的 5 处同步排空点与 eventfd 回调调它时不
// 打 tick 日志（设计 §6.5）；只有 td_on_ui_resume 打。
int32_t td_task_drain_ui_resumes(void) {
  int32_t drained = 0;
  for (;;) {
    pthread_mutex_lock(&g_td_ui_queue_lock);
    TdResumeNode* node = g_td_ui_queue_head;
    if (node != NULL) {
      g_td_ui_queue_head = node->next;
      if (g_td_ui_queue_head == NULL) g_td_ui_queue_tail = NULL;
    }
    pthread_mutex_unlock(&g_td_ui_queue_lock);
    if (node == NULL) {
      // 收尾复查（设计 §6.3）：持锁确认队空才清标志。复查与清标志
      // 在同一临界区内——入队的链入 + 标志读也在同一把锁下，故要么
      // 入队发生在复查前（复查见非空、不清标志、继续循环取走它），
      // 要么发生在复查后（入队见标志 0 而 post），不丢唤醒。
      pthread_mutex_lock(&g_td_ui_queue_lock);
      if (g_td_ui_queue_head == NULL) {
        g_td_ui_wake_pending = 0;
        pthread_mutex_unlock(&g_td_ui_queue_lock);
        break;
      }
      pthread_mutex_unlock(&g_td_ui_queue_lock);
      continue;  // 排空期间又有入队：不清标志，继续循环排空
    }
    TdTask* task = node->task;
    free(node);
    // 在调用线程（looper 回调时即 UI 线程）上执行入口函数。
    td_task_run_entry(task);
    ++drained;
  }
  return drained;
}

int32_t td_task_ui_queue_depth(void) {
  int32_t n = 0;
  pthread_mutex_lock(&g_td_ui_queue_lock);
  for (TdResumeNode* p = g_td_ui_queue_head; p != NULL; p = p->next) ++n;
  pthread_mutex_unlock(&g_td_ui_queue_lock);
  return n;
}

// D-75 H3: tick 入口（设计 §6.5/§6.6，native 回调入口，见
// td_runtime.h）。Activity.run() 经 nativeOnUiResume 调到这里，排空
// UI 恢复队列；排空且 n>0 时打一条 info 日志
// `task ui resume tick: drained <n>`（站点标记：V-D75-1 的时延 Δ
// 从 test-log.txt 的该行时间戳读；n==0 不打，免得空转刷屏）。旧的
// 5 处同步排空点（D-70 (ii) 的 4 处分发器 + 桥的 1 处）与 eventfd
// 回调不打此行——它们调 td_task_drain_ui_resumes()，不经过这里。
//
// H4 要接的桩（本项只做运行时入口与日志，不改 DEX 后端与 .so 桩）：
//   DEX：载体 Activity 类实现 Runnable + run()V（体为调
//     nativeOnUiResume() 后 return）+ native 方法 nativeOnUiResume()V
//     + __td_ui_handler 字段（设计 §6.2 清单）；
//   .so：aarch64_backend.cpp 的 kForwarders 加一项
//     {"TieDirectActivity", "nativeOnUiResume", "td_on_ui_resume"}
//     （activity_only；D-73 的 nativeOnTaskEvent 同款），即发
//     Java_<pkg>_TieDirectActivity_nativeOnUiResume 静态导出，单指令
//     分支到本函数；
//   注册：td_register_carrier_natives 加一项
//     {"nativeOnUiResume", "()V", (void*)td_on_ui_resume}（注释里的
//     20 项枚举同步改为 21，D-73 同款核对：DEX 引用的 native 在 .so
//     的 Java_* 导出里存在）。
// 签名 void() 是有意的：恢复队列是进程级的，与活动实例无关（设计
// §6.3），入口不需要 env/activity；转发桩传来的 JNI 入参（x0/x1）
// 忽略即可，不另设适配层。
void td_on_ui_resume(void) {
  int32_t n = td_task_drain_ui_resumes();
  if (n > 0) td_log(0, "task ui resume tick: drained %d", (int)n);
}

// eventfd 回调（ALooper 回调签名）：先排空 eventfd 计数器（水平触发下
// 不读会忙循环），再排空 UI 恢复队列。
static int32_t td_task_ui_resume_cb(int32_t fd, int32_t events, void* data) {
  (void)events;
  (void)data;
  uint64_t buf;
  for (;;) {
    ssize_t n = read(fd, &buf, sizeof(buf));
    if (n <= 0) break;  // EAGAIN（已空）或其它错误：停止读
  }
  td_task_drain_ui_resumes();
  return 1;
}

static void td_task_ui_attach_looper(void* looper) {
  if (looper == NULL) return;
#ifndef __ANDROID__
  if (ALooper_addFd == NULL) return;  // 宿主无 libandroid：不挂 looper
#endif
  pthread_mutex_lock(&g_td_sched_lock);
  if (g_td_ui_looper == looper && g_td_ui_eventfd >= 0) {
    pthread_mutex_unlock(&g_td_sched_lock);
    return;
  }
  if (g_td_ui_eventfd < 0) {
    int fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (fd < 0) {
      td_log(1, "task ui: eventfd failed (%d)", errno);
      pthread_mutex_unlock(&g_td_sched_lock);
      return;
    }
    g_td_ui_eventfd = fd;
  }
  if (g_td_ui_looper != NULL && g_td_ui_looper != looper) {
#ifndef __ANDROID__
    if (ALooper_removeFd != NULL)
      ALooper_removeFd((ALooper*)g_td_ui_looper, g_td_ui_eventfd);
#else
    ALooper_removeFd((ALooper*)g_td_ui_looper, g_td_ui_eventfd);
#endif
  }
  int rc = ALooper_addFd((ALooper*)looper, g_td_ui_eventfd,
                         TD_UI_RESUME_LOOPER_IDENT, TD_LOOPER_EVENT_INPUT,
                         td_task_ui_resume_cb, NULL);
  if (rc != 1) {
    td_log(1, "task ui: ALooper_addFd failed (%d)", rc);
    pthread_mutex_unlock(&g_td_sched_lock);
    return;
  }
  g_td_ui_looper = looper;
  pthread_mutex_unlock(&g_td_sched_lock);
}

// 写 eventfd 唤醒 looper（EINTR 重试；EAGAIN 即计数器已满——队列里已有
// 待处理项，回调会排空，故忽略）。
static void td_eventfd_wake(int fd) {
  uint64_t one = 1;
  ssize_t n;
  do {
    n = write(fd, &one, sizeof(one));
  } while (n < 0 && errno == EINTR);
}

// D-75 H2: Handler.post 的注入点（设计 §9）。默认指真 JNI post；
// 测试经 td_test_set_ui_post_fn 指计数替身（只计调用次数、不真
// post；drain 的执行仍由测试显式调），与 ALooper 弱符号 stub 同款
// 思路（宿主无 JVM 时 post 的 JNI 调用须可替换）。替身与真实现同
// 签名：入参为调用线程自己的 env（每次 td_jni_env() 现取，不缓存）、
// Handler、已缓存的 post 方法 id、Runnable（载体 Activity 实例）；
// 返回 1 表已 post、0 表失败（looper 已退出 / 抛异常）。
static int td_ui_post_real(void* env, void* handler, void* post_mid,
                           void* runnable) {
  unsigned char ok =
      td_jni_call_boolean_method(env, handler, post_mid, runnable);
  // 异常须清掉（td_jni_check_exception 清并置 sticky 码），否则挂起
  // 的异常会毒化调用线程下一次 JNI 调用；返回值假同样算失败。
  if (td_jni_check_exception(env)) return 0;
  return ok ? 1 : 0;
}

static TdUiPostFn g_td_ui_post_fn = td_ui_post_real;

// Test-only: replace the Handler.post call behind td_task_ui_wake.
// NULL restores the real JNI post. Never called by app code.
void td_test_set_ui_post_fn(TdUiPostFn fn) {
  g_td_ui_post_fn = (fn != NULL) ? fn : td_ui_post_real;
}

// D-75 H3: Handler 是否已建（只读快照，不 post）。合并协议的入队
// 侧用它区分两条路：Handler 已建时不 post 即不唤醒（待唤醒在途）；
// Handler 未建时旧 eventfd 路不参与协议，每次入队都写 eventfd。
static int td_task_ui_handler_built(void) {
  pthread_mutex_lock(&g_td_sched_lock);
  int built = (g_td_ui_handler != NULL);
  pthread_mutex_unlock(&g_td_sched_lock);
  return built;
}

// D-75 H2 的 eventfd 档（H3 从 td_task_ui_wake 抽出，行为不变）：
// 有 eventfd 即写；无 eventfd 时试着挂当前线程的 looper（UI 线程
// 首次恢复时挂接；工作池线程上 ALooper_forThread 一般为 NULL，
// 不挂接）。NativeActivity 与宿主走此档。
static void td_task_ui_wake_eventfd(void) {
  int fd;
  pthread_mutex_lock(&g_td_sched_lock);
  fd = g_td_ui_eventfd;
  pthread_mutex_unlock(&g_td_sched_lock);
  if (fd >= 0) {
    td_eventfd_wake(fd);
    return;
  }
  // 无 eventfd：试着挂当前线程的 looper（UI 线程首次恢复时挂接；
  // 工作池线程上 ALooper_forThread 一般为 NULL，不挂接）。
  void* looper = NULL;
#ifndef __ANDROID__
  if (ALooper_forThread != NULL) looper = ALooper_forThread();
#else
  looper = ALooper_forThread();
#endif
  if (looper != NULL) {
    td_task_ui_attach_looper(looper);
    pthread_mutex_lock(&g_td_sched_lock);
    fd = g_td_ui_eventfd;
    pthread_mutex_unlock(&g_td_sched_lock);
    if (fd >= 0) td_eventfd_wake(fd);
  }
}

// D-75 H2: 两档唤醒（设计 §6.1/§6.4/§6.5）。Handler 已建时优先
// Handler.post（载体 Activity 实例自身作 Runnable；post 用调用线
// 程自己的 env，每次 td_jni_env() 现取，不缓存 env；JNIEnv 不得跨
// 线程共用）。post 失败（返假/抛异常）时记一条 error 日志，本次唤
// 醒丢失（队列留待下一次排空点），不 panic、不重试、不回退 eventfd。
// Handler 未建、或本次 post 无法尝试（无 env/无方法 id/无 Activity
// 实例）时走现有 eventfd 路径（NativeActivity 与宿主不变）。
static void td_task_ui_wake(void) {
  // 快照须与 td_activity_init 的更新互斥（设计 §6.3）：一次持锁
  // 同时取 Handler 与 Activity 引用；post 本身在锁外做（JNI 调用
  // 不持运行时锁）。
  void* handler;
  void* activity;
  pthread_mutex_lock(&g_td_sched_lock);
  handler = g_td_ui_handler;
  activity = g_td_activity_jobject;
  pthread_mutex_unlock(&g_td_sched_lock);
  if (handler != NULL && activity != NULL) {
    void* env = td_jni_env();
    void* post_mid = NULL;
    if (env != NULL)
      post_mid = td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST);
    if (env != NULL && post_mid != NULL) {
      if (g_td_ui_post_fn(env, handler, post_mid, activity)) return;
      td_log(1, "task ui: Handler.post failed, wake lost");
      return;
    }
    // Handler 已建但本次 post 无法尝试：降级走 eventfd 路径。
  }
  td_task_ui_wake_eventfd();
}

static void td_task_ui_enqueue(TdTask* t) {
  TdResumeNode* node = (TdResumeNode*)td_alloc(sizeof(TdResumeNode));
  if (node == NULL) td_panic_alloc(0, 0);
  node->task = t;
  node->next = NULL;
  // D-75 H3: 合并协议（设计 §6.3）——持锁链入节点；标志 0→1 才记
  // “须 post”，否则不 post（已有待唤醒在途）。post 不在锁内做
  // （JNI 调用不持运行时锁）。
  int need_post;
  pthread_mutex_lock(&g_td_ui_queue_lock);
  if (g_td_ui_queue_tail != NULL) g_td_ui_queue_tail->next = node;
  else g_td_ui_queue_head = node;
  g_td_ui_queue_tail = node;
  need_post = !g_td_ui_wake_pending;
  g_td_ui_wake_pending = 1;
  pthread_mutex_unlock(&g_td_ui_queue_lock);
  if (need_post) {
    td_task_ui_wake();
    return;
  }
  // 已有待唤醒在途：Handler 路不再 post；旧 eventfd 路不参与本协
  // 议——Handler 未建时每次入队都写 eventfd，沿用 H2 前行为。
  if (!td_task_ui_handler_built()) td_task_ui_wake_eventfd();
}

void td_test_reset_tasks(void) {
  // 停池并等线程退出（join），再清 UI 队列与调度器身份。测试内单线程
  // 调；生产代码不调。任务对象不释放（无 GC，见本节首注释）。
  td_task_pool_stop();
  td_task_pool_wait_stopped();
  pthread_mutex_lock(&g_td_ui_queue_lock);
  TdResumeNode* q = g_td_ui_queue_head;
  g_td_ui_queue_head = NULL;
  g_td_ui_queue_tail = NULL;
  g_td_ui_wake_pending = 0;  // D-75 H3：复位即忘待唤醒（否则下一节
  // 首个入队见旧标志 1 而不 post）。
  pthread_mutex_unlock(&g_td_ui_queue_lock);
  while (q != NULL) {
    TdResumeNode* n = q;
    q = q->next;
    free(n);
  }
  pthread_mutex_lock(&g_td_sched_lock);
  if (g_td_pool_workers != NULL) {
    for (int32_t i = 0; i < g_td_pool_size; ++i) {
      pthread_mutex_destroy(&g_td_pool_workers[i].lock);
      pthread_cond_destroy(&g_td_pool_workers[i].cond);
    }
    free(g_td_pool_workers);
    g_td_pool_workers = NULL;
  }
  g_td_pool_stopped = 0;
  g_td_pool_live = 0;
  g_td_ui_thread_set = 0;
  g_td_dedicated_next_home = 0;
  // eventfd/looper 保持（进程级资源；looper 仍是同一线程的 looper，
  // 复用无妨）。UI 队列已排空。
  pthread_mutex_unlock(&g_td_sched_lock);
  // 第 4 阶段 C9：清挂起任务登记表（测试隔离；登记的任务对象本身不
  // 释放，见本节首注释——只摘条目并清反向登记标志，不碰任务状态）。
  pthread_mutex_lock(&g_td_task_lock);
  for (int i = 0; i < TD_TASK_REGISTRY_MAX; ++i) {
    if (g_td_task_registry[i].in_use && g_td_task_registry[i].task != NULL)
      g_td_task_registry[i].task->registry_registered = 0;
    g_td_task_registry[i].in_use = 0;
    g_td_task_registry[i].task = NULL;
  }
  pthread_mutex_unlock(&g_td_task_lock);
}
