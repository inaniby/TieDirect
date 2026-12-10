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

// Compare two strings by content (D-INT-103: == on 文本 is content
// equality, not pointer equality — td_string_from_utf8 allocates a
// fresh object per call, so two occurrences of the same literal are
// different pointers). Either argument may be NULL (treated as empty).
// Returns 1 when the contents are equal, 0 otherwise.
int32_t td_string_eq(const TdString* a, const TdString* b);

// Allocate an array object (§4.7: td_array_new(elem_size: i64, len:
// i64): ptr). Elements are zero-initialized. Returns NULL on a bad
// size/length or allocation failure.
TdArray* td_array_new(int64_t elem_size, int64_t len);

// 活动事件号（第 3 段 W6）：按 stdlib/活动.t 的声明顺序分配（第 1 阶段
// 规则，类内从 1 顺序编号）。运行时按此硬编码（D-INT-42 的先例）；
// sema 侧按声明顺序自动编号，跨套件对照测试
// tests/sema/test_sema.cpp 的 activity_event_numbers 核对两者一致。
// 新事件只可追加在末尾，不得插入或重排（事件号是 ABI）。
enum TdActivityEvent {
  TD_EVENT_CREATED = 1,           // 创建完毕
  TD_EVENT_PERMISSION_RESULT = 2, // 申请权限完毕
  TD_EVENT_ACTIVITY_RESULT = 3,   // 获得返回数据
  TD_EVENT_BROADCAST = 4,         // 获得广播
  TD_EVENT_KEY_DOWN = 5,          // 按键按下
  TD_EVENT_KEY_UP = 6,            // 按键抬起
  TD_EVENT_TOUCH_DOWN = 7,        // 触摸按下
  TD_EVENT_TOUCH_MOVE = 8,        // 触摸移动
  TD_EVENT_TOUCH_UP = 9,          // 触摸抬起
  TD_EVENT_PAGE_FINISHED = 10,    // 网页加载完毕
  TD_EVENT_PAGE_ERROR = 11,       // 网页加载失败
  TD_EVENT_PAGE_PROGRESS = 12,    // 网页加载进度
  TD_EVENT_JS_DIALOG = 13,        // 网页脚本弹窗（onJsAlert/onJsConfirm 共用）
  TD_EVENT_TTS_READY = 14,        // 语音合成就绪
  TD_EVENT_TTS_START = 15,        // 语音朗读开始
  TD_EVENT_TTS_DONE = 16,         // 语音朗读完成
  TD_EVENT_TTS_ERROR = 17,        // 语音朗读失败
  TD_EVENT_OVERLAY_TOUCH = 18,    // 悬浮窗触摸
  TD_EVENT_TTS_STOPPED = 19       // 语音朗读停止（第 4 阶段 B1-2；S4-B1-N2）
};

// Event registration / firing (§4.7, §3.8 #2). Stage-2 real dispatch
// (S2-N26/S2-N27): a fixed 256-entry registry keyed by
// (handle, class_name, event_no) -> fn_ptr. td_event_register upserts
// by the full key (re-registering the same key replaces the handler);
// td_event_fire looks up by (handle, event_no) and calls the most
// recently registered match, unpacking the TdArray* args pack into the
// handler's (handle, arg0, arg1, ...) registers (at most 7 event args;
// handlers take integer/pointer/text/bool params — float params arrive
// as raw bits in integer registers, see td_runtime.c).
// Firing an event with no registration logs a warning and returns 0.
void td_event_register(void* handle, const TdString* class_name,
                       int32_t event_no, void* fn_ptr);
int64_t td_event_fire(void* handle, int32_t event_no, void* args);
// D-INT-118: 分发决策（消费/透传）只看订阅，不看 fire 的返回值
// （void 处理块的 x0 未定义；设计 §4.3 的契约是“有处理块 → 调
// super”）。td_event_fire 的返回值仍是处理块的 x0，原样保留。
int td_event_has_handler(void* handle, int32_t event_no);

// Event args pack builder (for Java->native forwarders): build a
// TdString object from UTF-8 bytes (copied; len < 0 means NUL
// terminated). Returns NULL on allocation failure (panics like the
// other string constructors).
TdString* td_string_from_cstr(const char* s, int64_t len);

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

// D-INT-90: log a $code (CallCode) JNI call failure with the TieDirect
// tag. The generated CallCode sequence's fail paths otherwise only
// print via ART ExceptionDescribe (a non-TieDirect tag), which is
// invisible in a TieDirect-filtered logcat — the D-INT-89 device log
// showed no failure at all for exactly this reason, even though the
// $code$0 call never ran. reason: 1 = method lookup failed (NULL
// global ref / NULL method ID), 2 = the call threw an exception.
void td_log_code_call_fail(const char* method_name, int32_t reason);

// D-INT-91: capture a pending Java exception's class name + message
// with the TieDirect tag, and log them for a $code call. The D-INT-90
// device log proved GetStaticMethodID returns NULL for an existing
// $code$0, but the ART text that would say WHY (NoSuchMethodError vs
// VerifyError vs a class-link failure) is invisible in a
// TieDirect-filtered logcat. The generated CallCode fail paths call
// this BEFORE clearing the exception. It describes the exception
// (ART tag, full text), clears it, extracts the class name +
// message, and logs them with the TieDirect tag. method_name and
// descriptor are the probe that failed (the generated code passes the
// same strings it passed to GetStaticMethodID).
void td_log_code_call_exception(const char* method_name,
                                const char* descriptor);

// Generic error code for unmapped Java exceptions (stage-1 §4.5:
// td_jni_check_exception / td_jni_describe_exception already store 1;
// stage-3 W2 shares the value — an @异常映射 entry may map to any
// code >= 0, including 1).
#define TD_GENERIC_EXCEPTION_ERROR_CODE 1

// One @异常映射 entry (stage-3 W2): exception binary name (slashes,
// e.g. "java/io/IOException") -> error code. The table is built by
// generated code from the .d.t declarations; the runtime only reads it.
typedef struct TdExceptionMapping {
  const char* binary_name;
  int32_t code;
} TdExceptionMapping;

// Convert a pending Java exception to an error code (stage-3 W2,
// catch boundary): describe the original text first (C-2: never
// swallow a JNI failure without its original text), then clear it,
// resolve the exception class name via Class.getName, and look the
// binary name up in `mappings` (`count` entries); unmapped exceptions
// use the generic code TD_GENERIC_EXCEPTION_ERROR_CODE. Returns 0
// when no exception is pending (and leaves td_last_jni_error()
// untouched). Records the code in td_last_jni_error() otherwise.
int32_t td_jni_exception_code(void* env, const TdExceptionMapping* mappings,
                              int32_t count);

// JNI entry (stage-2, D-BE-12): saves the JavaVM*, fills the JNI
// cache slots (td_jni_init_cache), returns JNI_VERSION_1_6
// (0x00010006). On Android the real <jni.h> signature is used;
// on the host the ABI-equivalent void* form keeps the runtime
// compilable without an Android sysroot.
#ifdef __ANDROID__
#include <jni.h>
jint JNI_OnLoad(JavaVM* vm, void* reserved);
#else
int32_t JNI_OnLoad(void* vm, void* reserved);
#endif

// JNIEnv* for the current thread (NULL when no VM was saved or the
// thread cannot be attached). The pointer is cached thread-locally
// (a global JNIEnv* would be wrong under multiple threads). The VM is
// reached as (*vm)->GetEnv(vm, ...) — JavaVM* is a pointer to the
// JNIInvokeInterface* (NDK jni.h), not to the table itself (D-INT-43).
// GetEnv first; when it reports the thread detached (JNI_EDETACHED),
// AttachCurrentThread with JavaVMAttachArgs {JNI_VERSION_1_6,
// "TieDirect", NULL} ("jni thread attached" on success,
// "jni attach failed <code>" on failure). A thread attached here is
// detached only by td_jni_detach_current_thread, never implicitly.
// Detach this thread from the VM, but only when td_jni_env attached
// it: a no-op for the main thread and Java-originated threads (their
// env came from GetEnv). Runtime-owned threads must call it before
// they exit; stage 2 spawns none, so nothing calls it yet.
void* td_jni_env(void);
void td_jni_detach_current_thread(void);

// Fill the backend-emitted .bss JNI cache slots
// (__td_jni_class_<n> / __td_jni_method_<n>, n < TD_JNI_CACHE_COUNT):
// FindClass -> NewGlobalRef for the class slot, GetMethodID for the
// method slot. A failed lookup panics (fail-closed: a missing binding
// must explode at startup, not at the call site). No-op when no
// JNIEnv* is available (e.g. host runs without a JVM: slots stay 0).
void td_jni_init_cache(void);

// Read one filled cache slot (NULL when the slot is empty / out of
// range). The W5/W6 permission/broadcast calls read their method IDs
// through these instead of calling FindClass/GetMethodID per call.
void* td_jni_cached_class(int32_t slot);
void* td_jni_cached_method(int32_t slot);

// Load an app (DEX) class by dotted binary name via the Activity class
// loader (stage-3 W4). FindClass cannot see app DEX classes (C-2 /
// D-INT-28), so the Activity's class loader is used — the same dance
// as td_carrier_receiver_class, minus the receiver-name suffix swap.
// Returns a LOCAL ref (valid in the current JNI frame; the caller
// NewGlobalRefs it when caching). NULL on failure: the exception is
// described + cleared and the last JNI error is set (td_jni_failed).
void* td_jni_load_app_class(const char* dotted_name);

// Input pump (D-INT-26, stage-2 §5.2; Aster aui_on_input shape, design
// only). The activity argument is ANativeActivity* (kept as void*
// here so this header needs no Android types on the host).
//   td_input_init: remember the activity (for ANativeActivity_finish)
//     and install td_on_input_queue_created/destroyed as the activity's
//     input-queue callbacks, plus td_on_native_window_created/
//     destroyed/redraw_needed as the native-window callbacks
//     (D-INT-69: the window was never taken and never drew a frame,
//     so it stayed DRAW_PENDING and the starting window never
//     dismissed). NULL activity is a no-op. Also captures
//     act->vm and fills the JNI cache (D-INT-41: JNI_OnLoad never runs
//     under NativeActivity, so the VM must come from the activity).
//   td_on_input_queue_created/destroyed: looper attach/detach.
//   td_on_input: ALooper callback (fd, events, data); BACK key down
//     finishes the activity once (g_td_finished guard, D-INT-26).
//     Other KEY events fire #按键按下/#按键抬起 (keyCode, action
//     DOWN/UP); MOTION events fire #触摸按下/#触摸移动/#触摸抬起
//     (x, y in pixels, float truncated to int — the event pack carries
//     int64 slots only). The finished(handled) flag is the handler's
//     answer (true = consumed); unsubscribed events finish unconsumed
//     (handled=0). Input callbacks run on the main thread (D-INT-43),
//     so event blocks execute in-thread; no scheduler. Returns 1.
//   td_set_activity_handle / td_activity_handle: the main window
//     instance handle; the setter also best-effort writes the carrier
//     Activity's mNativeHandle field via JNI (skipped when no JNIEnv*
//     or no activity is known — the global handle is the fallback,
//     stage-2 §2.3).
void td_input_init(void* activity);
// D-INT-80: Activity-carrier entry (runtime half of
// nativeOnActivityCreate, the JNI method the generated onCreate
// calls after System.loadLibrary). env is the JNIEnv* of the
// calling thread, activity the carrier Activity jobject. Stores
// the activity (global ref, updated per instance), fills the JNI
// cache and registers the carrier natives (D-INT-41/45), and resets
// the per-instance BACK guard (D-INT-64). Also builds the UI-thread
// Handler once (D-75 H1, S4-D75-5 (a)): Looper.getMainLooper() ->
// new Handler(looper), kept as a global ref (td_ui_handler()); a
// creation failure only degrades (one error log, handler stays NULL),
// init still returns 1. Returns 1 on success, 0
// when the VM/env/activity is missing (fail-closed). Does NOT
// install input-queue or native-window callbacks: the Activity
// path has no AInputQueue and no native window (dispatchTouchEvent
// / dispatchKeyEvent replace the pump).
int32_t td_activity_init(void* env, void* activity);
void td_on_input_queue_created(void* activity, void* queue);
void td_on_input_queue_destroyed(void* activity, void* queue);
int32_t td_on_input(int32_t fd, int32_t events, void* data);
// Native window lifecycle (D-INT-69): created stores the window,
// sets the buffer format to RGBA_8888 (D-INT-78), and draws the
// first frame (opaque black, format-aware); destroyed clears it;
// redraw_needed only refreshes the stored pointer (D-INT-73: no
// frame on redraw — it would cover rendered View content).
// D-INT-75 removed the creation frame as a decisive experiment;
// D-INT-78 restored it (the experiment exonerated the frame, and
// pure-native activities need it to dismiss the starting window).
// td_native_window returns the stored ANativeWindow* (NULL when
// none), for future drawing (V3).
void td_on_native_window_created(void* activity, void* window);
void td_on_native_window_destroyed(void* activity, void* window);
void td_on_native_window_redraw_needed(void* activity, void* window);
void* td_native_window(void);
void td_set_activity_handle(void* handle);
void* td_activity_handle(void);
// The running Activity instance as a jobject (its clazz); NULL when
// no activity is known. D-INT-56: the compiler lowers a $code call's
// activity argument to a CallBuiltin of this function, so the $code
// method receives a legal Java object (the carrier Activity, also a
// Context) instead of the native Tiecode activity struct pointer.
void* td_activity_jobject(void);
// D-75 H1: the cached UI-thread Handler (android.os.Handler bound to
// the main looper), built once by td_activity_init; NULL when not
// built (no JVM, or creation failed and the runtime runs degraded).
// H2 posts the carrier Activity (as Runnable) through it.
void* td_ui_handler(void);
// D-INT-66: carrier field access for native code. An Activity `this`
// field read/write in a native function is lowered to these helpers
// (by string-table id: field name + JNI descriptor) instead of a
// plain load/store on the native object, so native code and @code
// see one value -- the carrier's. The generic pair moves the raw JNI
// value as int64_t (object ref / integer / bool; float/double as raw
// bits); the _text pair converts between java.lang.String and
// TdString*. Fail-closed: a missing JNI/env/carrier/field logs and
// returns 0 / no-ops.
int64_t td_activity_field_get(int32_t name_id, int32_t sig_id);
void td_activity_field_set(int32_t name_id, int32_t sig_id, int64_t value);
int64_t td_activity_field_get_text(int32_t name_id, int32_t sig_id);
void td_activity_field_set_text(int32_t name_id, int32_t sig_id,
                                int64_t value);

// Java->native forwarders (stage-2 §2.3). The backend emits the
// Java_* symbols as one-instruction branches to these helpers; all
// conversion lives here. The first argument is JNIEnv* (void*), the
// second the carrier jclass, then the native method's arguments.
//   td_on_permission_result(env, clazz, handle, request_code,
//     permissions /* String[] */, grant_results /* int[] */)
//   td_on_activity_result(env, clazz, handle, request_code,
//     result_code, data /* Intent, may be NULL */)
//   td_on_broadcast(env, clazz, handle, action /* String */,
//     intent /* Intent, may be NULL */)
// Each looks its request/receiver up in the tables below; an unknown
// request code (or no receiver) is logged and dropped, never a crash.
// The broadcast/activity-result events carry the Intent object in the
// last pack slot (stage-3 W6 Extras: the handler reads extras through
// binding calls on the 意图 parameter; NULL intent -> NULL slot).
void td_on_permission_result(void* env, void* clazz, int64_t handle,
                             int32_t request_code, void* permissions,
                             void* grant_results);
void td_on_activity_result(void* env, void* clazz, int64_t handle,
                           int32_t request_code, int32_t result_code,
                           void* data);
void td_on_broadcast(void* env, void* clazz, int64_t handle,
                     void* action, void* intent);
// D-INT-80: Activity-carrier forwarders. The backend emits the
// Java_* symbols as one-instruction branches to these helpers
// (nativeOnStart branches to the backend-generated
// td_on_start_dispatch_created instead — it is not a runtime
// function, so it is not registered here; nativeOnActivityCreate
// is a backend-generated full function for the same reason).
//   td_activity_destroy(env, clazz, activity): nativeOnDestroy
//     half — runs the destroy teardown (receiver unregister on
//     the owner's Context + JS ref release) on the carrier
//     Activity jobject.
//   td_on_touch_event(env, clazz, handle, event):
//     dispatchTouchEvent half — same event numbers (7/8/9) and
//     2-slot (x, y) pack as the input pump's MOTION branch.
//   td_on_key_event(env, clazz, handle, event):
//     dispatchKeyEvent half — BACK DOWN finishes once
//     (g_td_finished guard, Activity.finish() via JNI); other
//     DOWN/UP fire #按键按下/#按键抬起 (5/6) with a 1-slot
//     keyCode pack, same as the pump's KEY branch.
// Boolean forwarders return 1 when the event was consumed.
void td_activity_destroy(void* env, void* clazz, void* activity);
unsigned char td_on_touch_event(void* env, void* clazz, int64_t handle,
                                void* event);
unsigned char td_on_key_event(void* env, void* clazz, int64_t handle,
                              void* event);
void td_on_debug_dispatch_probe(void* env, void* clazz, void* activity,
                                void* event, int32_t super_result);
// S4-SF：唯一剩下的 debug native 入口——DEX 侧诊断行经此转发进
// td_log（DEX 侧无日志入口；走 android.util.Log 会断掉用户上传
// test-log.txt 的工作流）。NULL env / NULL msg 早退；取串后异常
// 待处理时先 Describe 再 Clear、不打行。
void td_on_debug_log(void* env, void* clazz, void* msg);
// Stage-3 W5 forwarders (design §4.2/§4.3): the five template carrier
// classes' native methods. Same shape as the three above; W6 bodies
// dispatch the matching 活动 event (event numbers TD_EVENT_* above);
// unsubscribed events are dropped by td_event_fire (warn, return 0).
// Boolean forwarders return the handler's answer (true = consumed /
// override / dismiss); with no handler they return 0 (false: the safe
// default -- do not consume the touch / do not override the URL / do
// not dismiss the JS dialog). shouldOverrideUrlLoading has no event
// (design §4.2: only forward, never intercept) and always returns 0.
//   td_on_page_finished(env, clazz, handle, webview, url)
//   td_on_received_error(env, clazz, handle, webview, code, desc, url)
//   td_on_should_override_url_loading(env, clazz, handle, webview, url)
//   td_on_progress_changed(env, clazz, handle, webview, progress)
//   td_on_js_alert(env, clazz, handle, webview, url, message, result)
//   td_on_js_confirm(env, clazz, handle, webview, url, message, result)
//   td_on_tts_init(env, clazz, handle, status)
//   td_on_tts_start/done/error(env, clazz, handle, utterance_id)
//   td_on_tts_stop(env, clazz, handle, utterance_id, interrupted)
//     （D-INT-104：话语被停止，只做任务分发；第 4 阶段 B1-2：
//     另发 19 号用户事件 语音朗读停止(话语编号)，任务分发在先、
//     事件分发在后）
//   td_on_overlay_touch(env, clazz, handle, view, event)
// JS-interface forwarders run on the WebView JS thread, not the main
// thread: their bodies must never touch UI directly (design §4.3).
void td_on_page_finished(void* env, void* clazz, int64_t handle,
                         void* webview, void* url);
void td_on_received_error(void* env, void* clazz, int64_t handle,
                          void* webview, int32_t error_code, void* description,
                          void* failing_url);
unsigned char td_on_should_override_url_loading(void* env, void* clazz,
                                                int64_t handle, void* webview,
                                                void* url);
void td_on_progress_changed(void* env, void* clazz, int64_t handle,
                            void* webview, int32_t progress);
unsigned char td_on_js_alert(void* env, void* clazz, int64_t handle,
                             void* webview, void* url, void* message,
                             void* result);
unsigned char td_on_js_confirm(void* env, void* clazz, int64_t handle,
                               void* webview, void* url, void* message,
                               void* result);
void td_on_tts_init(void* env, void* clazz, int64_t handle, int32_t status);
void td_on_tts_start(void* env, void* clazz, int64_t handle,
                     void* utterance_id);
void td_on_tts_done(void* env, void* clazz, int64_t handle,
                    void* utterance_id);
void td_on_tts_error(void* env, void* clazz, int64_t handle,
                     void* utterance_id);
void td_on_tts_stop(void* env, void* clazz, int64_t handle,
                    void* utterance_id, int32_t interrupted);
unsigned char td_on_overlay_touch(void* env, void* clazz, int64_t handle,
                                  void* view, void* event);
// 第 4 阶段 C13：任务事件通用转发（设计稿 §9.1；决策 S4-C6 (a)；
// 运行时契约见 DEVIATIONS.md D-73）。载体回调方法在既有 native 转发
// 之外另调的通用 native 方法（`nativeOnTaskEvent(JIJ)V`，每类各声明
// 一份：TieDirectActivity、TieDirectTtsInitListener、
// TieDirectTtsProgressListener），载体只转发句柄+事件+参数，不理解
// 任务语义。
//   td_on_task_event(env, clazz, handle, event_no, arg)：
//     handle = mNativeHandle（应用转发句柄，与其它载体 native 同款；
//       只作日志，不查表）；event_no = TD_EVENT_*（2 权限结果、
//       14 语音合成就绪、15 语音朗读开始、16 语音朗读完成、17 语音
//       朗读失败）；arg = 任务登记句柄（int64）：权限取请求码（载体
//       以 int-to-long 转发），TTS 取 0（话语序号是 "td-tts-<n>"
//       字符串后缀，只由既有 nativeOnTts* 分发器解析，载体不解析）。
//     行为：arg != 0 时按句柄查 td_task_registry，查到且任务仍 pending
//       即 td_task_resume（恢复投递回顾属调度器）；查不到时静默丢弃
//       （预期状态：既有分发器刚完成并注销了该任务）；arg == 0 时无
//       句柄可查（TTS 侧由既有分发器完成任务，本调用只是通知）。
//     未知的 event_no 只打日志、不崩溃。结果数据（权限的已授予/永久
//     拒绝、TTS 的话语序号）不走本通道，仍由既有 native 分发器携带
//       ——任务完成只在一处发生，不重复。env 为 NULL 时无操作。
void td_on_task_event(void* env, void* clazz, int64_t handle,
                      int32_t event_no, int64_t arg);

// Pending-callback tables (stage-2 §3.2/§3.5). Kinds share one 16-slot
// FIFO; a full table makes the registering call fail (the W5/W6
// builtins report that, td_request_permission returns false).
// Event numbers are supplied by the compiler at request time (the
// runtime cannot derive them: event numbers are per-class declaration
// order, known only to sema — see stage2/w3-w4-NOTES.md).
#define TD_REQUEST_PERMISSION 0
#define TD_REQUEST_ACTIVITY_RESULT 1
#define TD_REQUEST_MAX 16
// Register (or update, when code+kind already exist) a pending
// callback. Returns 1 on success, 0 when the table is full.
int td_request_register(int32_t kind, int32_t code, void* handle,
                        int32_t event_no);
// Look a pending callback up by (kind, code). Returns 1 and fills the
// outputs on a hit, 0 on a miss.
int td_request_lookup(int32_t kind, int32_t code, void** handle_out,
                      int32_t* event_no_out);
// Drop a pending callback (after its result arrived).
void td_request_remove(int32_t kind, int32_t code);
// The broadcast receiver (stage-2 §3.5, multi-action since stage-3
// W6 §7.3): ONE receiver instance (one global ref, one IntentFilter)
// serves many actions. td_receiver_register records one (handle,
// event_no) per action string; registering the same action twice
// returns 0 (S2-N20's duplicate rule, now per-action); different
// actions share the instance. td_receiver_lookup finds the entry for
// an action (the onReceive dispatch key). The destroy hook still
// unregisters everything (C-8); td_unregister_receiver_action is the
// USER api (注销广播接收器) that drops one action only (unknown action
// -> returns 0, logs, no crash).
#define TD_RECEIVER_MAX_ACTIONS 16
int td_receiver_register(void* handle, int32_t event_no,
                         const char* action);
int td_receiver_lookup(const char* action, void** handle_out,
                       int32_t* event_no_out);
int td_receiver_action_count(void);

// Permission / broadcast builtins (stage-2 §3, W5/W6). The compiler
// resolves the 活动 methods 请求权限 / 权限已授予 / 应显示权限说明 /
// 注册广播接收器 to these (CallBuiltin); all return 1 (true) / 0
// (false) in the low word of x0 (the IR 逻辑型 result).
//   td_request_permission(handle, permission, event_no, request_code):
//     Already granted -> fires #申请权限完毕(permission, 真, 假)
//     synchronously (S2-N15) and returns 1. Otherwise registers the
//     pending callback (full table -> logs "permission queue full" and
//     returns 0, S2-N16) and issues Activity.requestPermissions.
//     The result arrives through td_on_permission_result, which looks
//     the code up in the request table and fires the event.
//   td_check_permission(permission): Context.checkSelfPermission == 0.
//     Any JNI failure (or no activity / no JVM) returns 0.
//   td_should_show_rationale(permission): Activity's
//     shouldShowRequestPermissionRationale, same failure rule.
// One entry of a RegisterNatives table (D-INT-45). Same layout as
// JNINativeMethod in jni.h: name, signature, function pointer.
typedef struct {
  const char* name;
  const char* signature;
  void* fn_ptr;
} TdJNINativeMethod;

//   td_register_carrier_natives(): registers the DEX carrier classes'
//     native methods with the VM (D-INT-45). Static (by-name)
//     registration is invisible on device: the .so is loaded by the
//     framework with android_dlopen_ext in the class-loader namespace,
//     never through System.loadLibrary, so ART's by-name lookup finds
//     none of the Java_* symbols even though they are exported (device:
//     twelfth retest, UnsatisfiedLinkError on nativeOnPermissionResult
//     after the permission dialog was answered). This registers the
//     fourteen DEX native methods explicitly with their C function
//     pointers, so no by-name lookup is needed: the Activity's two, the
//     Receiver's one, and the stage-3 W5 template classes' eleven
//     (WebViewClient 3, WebChromeClient 3, TTS init 1, TTS progress 3,
//     overlay 1). Idempotent; no-op when there is no JNIEnv/activity
//     yet, and it skips any method the carrier class does not declare
//     (a plain NativeActivity app has no DEX carrier at all). Called
//     from td_input_init once the VM/env/activity are ready; JNI_OnLoad
//     cannot do it (no activity instance there, and the app classes are
//     invisible to its FindClass).
//   td_register_natives_for_class(dotted_name, methods, count): the
//     per-class form for JS interface classes (stage-3 W5, design
//     §4.3): JS method names/signatures are per-app, so they cannot
//     sit in the static table above. Loads the class via the Activity
//     class loader (td_jni_load_app_class), probes each method with
//     GetStaticMethodID (miss = info-level skip, D-INT-46) and
//     registers the declared ones. Returns the number registered, or
//     -1 when the class itself cannot be loaded. Called from
//     td_input_init for every class in the backend-emitted
//     __td_js_methods table (stage-3 W6), and from td_js_interface_wrap
//     for classes registered after startup (none in W6: the table is
//     complete at build time).
void td_register_carrier_natives(void);
int32_t td_register_natives_for_class(const char* dotted_name,
                                      const TdJNINativeMethod* methods,
                                      int32_t count);

// JS interface instances (stage-3 W5, design §4.3): the WebView holds
// only a weak reference to the object passed to addJavascriptInterface,
// so the runtime keeps a global ref per JS interface instance (same
// .bss global-ref shape as the stage-2 receiver hold, §3.5). Hold is
// capped at 16 instances (one app rarely exposes more; a 17th hold
// logs a warn and returns 0). td_js_interface_release_all deletes
// every held global ref; the onDestroy hook calls it (same hook as
// the receiver unregister, C-8). td_js_interface_hold_count is the
// test/observation accessor.
int32_t td_js_interface_hold(void* instance);
void td_js_interface_release_all(void);
int32_t td_js_interface_hold_count(void);

// JS interface method table (stage-3 W6, design §4.3): one entry per
// @JavascriptInterface method, emitted by the AArch64 backend from the
// IR (the trampoline is an IR-synthesized native function; see
// ir_builder.cpp). td_input_init walks the table (after the carrier
// natives) and registers each class's natives with
// td_register_natives_for_class. Both symbols are weak: an app
// without JS methods emits no table, and the walk is skipped
// (count == NULL -> 0 entries).
//   class_name: dotted DEX class name, e.g. "com.example.demo.JsBridge"
//   method_name: the DEX native name, e.g. "nativeJs_问候"
//   signature: JNI descriptor, e.g. "(JLjava/lang/String;)Ljava/lang/String;"
//   fn_ptr: the trampoline's address (a compiled native function).
typedef struct {
  const char* class_name;
  const char* method_name;
  const char* signature;
  void* fn_ptr;
} TdJsMethodEntry;
__attribute__((weak)) extern const TdJsMethodEntry __td_js_methods[];
__attribute__((weak)) extern const int64_t __td_js_method_count;

// JS trampoline helpers (stage-3 W6, design §4.3): String conversion
// at the JNI boundary, called by the IR-synthesized trampolines.
// td_js_arg_string(env, jstr): jstring -> TdString* (NULL on NULL
// input or allocation failure; the Tie method then sees a NULL text).
// td_js_result_string(env, text): TdString* -> jstring (NULL on NULL
// input or failure; JS sees null). Both return local refs owned by
// the caller's JNI frame.
// td_js_interface_wrap(handle, simple_name): (W6 §4.3) build the DEX
// shadow instance for a Tie bridge object: loads "<pkg>.<simple>"
// (the package from the running Activity's class, D-INT-42 suffix
// swap), news it with <init>(J)V passing the Tie handle, holds it
// (td_js_interface_hold, C-8) and returns the jobject (a local ref)
// for addJavascriptInterface. Returns NULL on any failure (the caller
// must not pass the raw Tie handle to addJavascriptInterface).
// simple_name is a TdString* (like every other runtime builtin's
// text argument): the compiler passes a string literal, the runtime
// reads its UTF-8 data. (W6 fix: the first version took a C string,
// which the compiler cannot produce from a Tie 文本 without a helper.)
// JS-interface methods run on the WebView JS thread, not the main
// thread: their bodies must never touch UI directly (design §4.3).
TdString* td_js_arg_string(void* env, void* jstr);
void* td_js_result_string(void* env, const TdString* text);
void* td_js_interface_wrap(void* handle, const TdString* simple_name);

//   td_unregister_receiver_action(handle, action): (W6 §7.3) drops one
//     action from the table and re-registers the instance with the
//     remaining actions (or unregisters the instance when none are
//     left). Unknown action -> 0 + warn log, no error. The destroy
//     hook's full unregister (C-8) is untouched by this.
//   td_start_activity_for_result(handle, intent, event_no,
//     request_code): (W6 §7.2) registers the pending callback
//     (TD_REQUEST_ACTIVITY_RESULT, full table -> 0, S2-N16) and issues
//     Activity.startActivityForResult(intent, code). The result arrives
//     through td_on_activity_result, which fires
//     #获得返回数据(request_code, result_code, data_text, intent).
//     Any JNI failure drops the entry again and returns 0.
int32_t td_request_permission(void* handle, const TdString* permission,
                              int32_t event_no, int32_t request_code);
int32_t td_check_permission(const TdString* permission);
int32_t td_should_show_rationale(const TdString* permission);
int32_t td_register_receiver(void* handle, const TdString* action,
                             int32_t event_no);
int32_t td_unregister_receiver_action(void* handle,
                                      const TdString* action);
//   td_broadcast_send(handle, action): （第 3 件）经当前 Activity
//     的 sendBroadcast 发出指定动作的 Intent；发送前 setPackage 为
//     应用自己的包名（不往外漏）。无事件号/请求码。失败返 0。
int32_t td_broadcast_send(void* handle, const TdString* action);
int32_t td_start_activity_for_result(void* handle, void* intent,
                                     int32_t event_no,
                                     int32_t request_code);

// ---------------------------------------------------------------------------
// 第 4 阶段 C6：协程运行时调度器（设计稿 stage4/STAGE4-CORO-DESIGN.md
// §7、§10.1；决策 S4-C3/S4-C9/S4-C14/S4-C15；D-48/D-53/D-58–D-61）。
//
// 任务对象（TdTask，见 td_runtime.c）与状态机帧分离（S4-C7 (b1)）：
// 任务对象是堆上句柄（状态/结果/错误/取消/等待者链表），帧由任务对象
// 持有；任务终态时帧连带释放（结果已先抄进任务对象的 result_bits，
// 等待者读任务对象、不读已释放的帧）。任务对象本身不回收（无 GC，
// 与 TdString/TdArray 同款；指针归 Tie 代码持有，终态后仍可查
// 是否完成/错误码）。
//
// 帧固定前缀（D-58：__result 移到固定前缀之后、且 void T 也占一个
// 8 字节槽位，故以下偏移与 T 无关；运行时按常量偏移读写）：
//   __state@8 (i32) / __task@16 (ptr) / __err_code@24 (i32) /
//   __err_msg@32 (ptr) / __cancelled@40 (u8) / __home_sched@44 (i32) /
//   __result@48 (T 大小；void T 为 8 字节哑槽位)。
// ---------------------------------------------------------------------------

// 取消码（S4-C9 (c) + D-46）：专用负值，与用户码（>= 0）与 @异常映射
// 通用码 1 均不重叠。C7 单测断言其值满足约束。
#define TD_TASK_CANCELLED (-1)

// 超时码（桥第二批 S4-E16）：10 个桥方法的超时重载到时以该码失败
// （超时 ≠ 取消）。任务错误码，不是诊断码（见 DEVIATIONS 桥第二批
// 条目）。-1 已占（TD_TASK_CANCELLED；另 TTS 状态码 -1 作任务失败码
// 是 D-72 既有用例），-2 已占（通知频道未建）。
#define TD_TASK_TIMEOUT (-3)

// 归属调度器编号（S4-C3 (a1)+(b1)；帧 __home_sched 字段）：0 = UI 线程
// （主线程）；1..N = 工作池线程编号（1 起，N = 在线 CPU 数）；
// > N = 独立线程编号（每 独立线程=真 的任务一个，单调分配）。
#define TD_TASK_HOME_UI 0

// 状态机帧固定前缀字段偏移（D-58；与 T 无关，见本节首注释）。
enum TdTaskFrameOffsets {
  TD_TASK_FRAME_STATE = 8,       // __state i32（-1 = 已完成）
  TD_TASK_FRAME_TASK = 16,       // __task ptr（所属任务对象）
  TD_TASK_FRAME_ERR_CODE = 24,   // __err_code i32
  TD_TASK_FRAME_ERR_MSG = 32,    // __err_msg ptr (TdString*)
  TD_TASK_FRAME_CANCELLED = 40,  // __cancelled u8（逻辑型）
  TD_TASK_FRAME_HOME_SCHED = 44, // __home_sched i32
  TD_TASK_FRAME_RESULT = 48      // __result（T 大小；void T 占 8 字节）
};

// 任务终态（观测用；td_task_is_done 只报是否终态，不分终态种类）。
enum TdTaskState {
  TD_TASK_STATE_PENDING = 0,
  TD_TASK_STATE_OK = 1,
  TD_TASK_STATE_FAILED = 2,
  TD_TASK_STATE_CANCELLED = 3
};

// 任务 helper（设计稿 §10.1 清单；调用约定见 DEVIATIONS.md D-48/D-53）。
//   td_task_new(frame, entry) -> 任务对象：建任务、绑帧、置帧 __task 与
//     固定前缀初值（__state=0、__err_code=0、__cancelled=假、
//     __err_msg=空、__home_sched=当前调度器）；归属按调用点当前线程
//     （S4-C3 (a1)）。帧/entry 为 NULL 时返回 NULL（平台任务占位除外，
//     见 C9）。分配失败即 td_panic_alloc（fail-closed，与字符串构造同款）。
//   td_task_new_dedicated(frame, entry)：同 td_task_new，但任务归属一条
//     独立线程（S4-C14 (a)：每任务一线程；线程在首次恢复时起，用完即回收）。
//     由编译器在 @异步方法(独立线程=真) 的调用点发出（见 D-59）。
//   td_task_complete(task)：任务以值完成（结果已由状态机先写进帧
//     __result，本函数把它抄进任务对象后释放帧）；唤醒等待者（恢复投递
//     到各自的归属调度器）。终态任务上调用是无操作。
//   td_task_fail(task, code, msg)：任务以失败完成（code >= 0 为用户码；
//     msg 为借用的 TdString*，可为 NULL）；同样唤醒等待者。终态上无操作。
//   td_task_cancel(task)：协作式取消（S4-C1 (a1)+(b1)+(c1)、D-60）：
//     只置标志并立即把挂起中的任务转为已取消态（取消码
//     TD_TASK_CANCELLED），唤醒其等待者；挂起中的任务另投递一次恢复，
//     使其在恢复点感知取消后退出（运行中的段不受影响，跑完当前段才停）。
//     返回 1 表本次调用成功把任务置为取消，0 表任务已终态/已取消。
//   td_task_await_register(awaited, waiter) -> T：登记 waiter 为 awaited
//     的等待者（D-53：非浮点 T 走 x0）；awaited 已成功时直接回值且不登记；
//     已失败/已取消时把同一错误/取消写进 waiter 帧前缀并把 waiter 转为
//     同一终态（唤醒 waiter 的等待者），回占位值 0；未决时登记并回占位值 0。
//     waiter 已取消时取消优先（S4-C2 (a1)），不登记。awaited/waiter 任一
//     为 NULL 时回 0 且不登记。
//   td_task_await_register_f32/_f64：T = f32/f64 的同款入口（D-53；
//     返回值走 s0/d0；本体与非浮点入口共享，见 td_runtime.c）。
//   td_task_resume(task)：把任务的入口函数投递到其归属调度器执行
//     （UI 线程 / 工作池 / 独立线程）；终态任务上是无操作（只做帧清理）。
//     平台回调（C9/C13 的 nativeOnTaskEvent）经此恢复挂起任务。
//   td_task_finish(task)：热启动调用点在同步执行第 0 段之后调（D-61）：
//     任务若已终态则释放其帧（恢复路径的帧释放在 td_task_resume 的
//     跑后清理；热启动路径无恢复包装，须由此补）；未终态时无操作。
//   td_task_is_done(task)：任务是否已终态（成功/失败/取消任一）；
//     NULL 任务报 1（无任务可等，视同已决——调用方不得对空任务等待）。
//   td_task_home_sched(task)：观测用：任务的归属调度器编号；NULL 报 -1。
void* td_task_new(void* frame, void* entry);
void* td_task_new_dedicated(void* frame, void* entry);
void td_task_complete(void* task);
void td_task_fail(void* task, int32_t code, const TdString* msg);
int32_t td_task_cancel(void* task);
int64_t td_task_await_register(void* awaited, void* waiter);
float td_task_await_register_f32(void* awaited, void* waiter);
double td_task_await_register_f64(void* awaited, void* waiter);
void td_task_resume(void* task);
void td_task_finish(void* task);
int32_t td_task_is_done(void* task);
int32_t td_task_home_sched(void* task);
// 观测用（任务<T> API 的运行时侧：是否成功/是否取消/错误码/错误信息
// 由 C7 经此接线；C6 单测亦用此断言传播结果）：
//   td_task_state(task)：TdTaskState（NULL 报 PENDING 之外的 -1）；
//   td_task_error_code(task)：失败码（成功时 0；取消时
//     TD_TASK_CANCELLED；NULL 报 0）；
//   td_task_error_message(task)：失败信息（借用指针；无错误时 NULL）。
int32_t td_task_state(void* task);
int32_t td_task_error_code(void* task);
const TdString* td_task_error_message(void* task);

// 第 4 阶段 C9：平台任务形态——权限（设计稿 §8.2、§9.2；决策
// S4-C5 (a)、S4-C6 (a)；运行时契约见 DEVIATIONS.md D-69–D-71）。
//
// 挂起任务登记表（td_task_registry，句柄 → 任务指针；native 侧）：
// 运行时创建平台任务时登记，任务终态时注销（终态转移点与取消处）；
// 分发器按句柄查任务，查到按事件恢复状态机（恢复投递到归属调度器），
// 查不到（已终态/已注销）丢弃并打日志，不崩溃（与 td_event_fire
// 无订阅时丢弃一致）。句柄的含义由平台操作定：权限取请求码（sema
// 按调用点确定性分配的 int32，见 td_request_permission_task）。
// 句柄命名空间按操作分段（D-INT-104，见 DEVIATIONS.md D-77）：
// 权限用小整数请求码（int32 范围），TTS 用
// TD_TASK_HANDLE_TTS_BASE + 朗读序号（见下 C10 块）——两段永不
// 相交，同一登记表里不同操作的任务永不撞句柄（D-INT-104 前两段
// 共用裸序号：TTS 序号 2 与权限码 2 相撞，循环演示第 2 轮被
// duplicate handle 拒掉）。
// 表为固定 32 槽（权限的待决请求表同为 16 槽，先满的是请求表）；满
// 或句柄重复时登记失败并打日志（不覆盖已有条目——覆盖会使先登记的
// 任务永挂起；调用方须使任务失败，不静默挂死）。
//   td_task_registry_register(handle, task)：1 成功 / 0 满或重复。
//   td_task_registry_lookup(handle)：任务指针，未登记时 NULL。
//   td_task_registry_remove(handle)：摘掉条目（未登记时无操作）。
//   td_task_new_platform()：新建无帧无入口的状态占位任务（与组
//     全部完成 任务同款形态，见 td_task_group_all_done_task_new；
//     只承载终态，供 `等待` 登记，本身永不执行入口）。归属按调用点
//     当前线程（S4-C3 (a1)，与 td_task_new 同款）。
//   td_task_complete_with_result(task, result_bits)：占位任务以值
//     完成（结果由调用方先行构造，见下）；有帧任务上与
//     td_task_complete 等价（帧 __result 覆盖设定值）。终态上无操作。
//   td_task_on_ui_thread()：调用线程是否为已记录的 UI 线程（主线程）。
int td_task_registry_register(int64_t handle, void* task);
void* td_task_registry_lookup(int64_t handle);
void td_task_registry_remove(int64_t handle);
void* td_task_new_platform(void);
void td_task_complete_with_result(void* task, int64_t result_bits);
int32_t td_task_on_ui_thread(void);

// 第 4 阶段 E3：事件 → 任务桥——桥等待者表（设计稿
// stage4/STAGE4-EVENT-BRIDGE-DESIGN.md §5.1/§5.2；决策 S4-E3 (a)；
// 偏差 D-E1：表容量 32 与满表行为是本设计新定）。
//
// 桥等待者表：固定 32 条数组，键为 (handle, event_no, filter)
// 三元组——与 td_task_registry 的裸 int64 句柄键不同（filter 是
// 字符串、编不进 int64），故另建一张表、不复用登记表。每条：活动
// 句柄、事件号、过滤（广播动作为 TdString*，按内容比对；其余事件
// 为空）、占位任务指针（td_task_new_platform() 建）、结果种别
// （决定完成时调 E5 的哪个结果构造器）、监视事件集（成功事件号与
// 失败事件号；本批只有网页加载一对有失败事件（E7：
// 下一次网页加载完毕 的 fail_event = 网页加载失败 11），其余条目的
// 失败事件号为空 = 0）。
// filter 比对（§5.1）：广播动作按内容比对（td_string_eq，
// D-INT-103）；两边都为空（非广播事件）时匹配；空动作与 NULL 动作
// 不匹配任何广播。同一键可重复登记（S4-E5：同一事件两次调用是两
// 个独立等待者）；满表时登记失败并打日志 "bridge table full"（不
// 覆盖、不 panic——满表是运行期订阅过多，不是编译器 bug；调用方须
// 使任务以通用码 1 失败，见 td_bridge_next_*）。
//   td_bridge_register(handle, event_no, filter, task, result_kind,
//     fail_event_no, filter_int, alt_success_event)：登记一条，1 成功 /
//     0 满（task 为 NULL 时 0）；成功时任务记 bridge_registered = 1
//     （E6 终态摘除用）。filter_int：桥第二批 int32 过滤值（事件 3 取
//     请求码、事件 12 取目标进度阈值；其余事件不用，传 0）。
//     alt_success_event：桥第二批第二成功事件号（进度配对：完毕 10；
//     其余事件不用，传 0）。
//   td_bridge_lookup(handle, event_no, filter)：按三元组查，返回首
//     条匹配的任务指针，未登记时 NULL（重复登记时返回首条）。
//   td_bridge_remove_task(task)：摘掉该任务的全部桥条目并清标志
//     （未登记时无操作；E6 终态摘除与入口的失败路径用）。
//   第 4 阶段 E6（设计稿 §6.1/§6.3；决策 S4-E4 (a)）：任务终态时
//     （完成/失败/取消——td_task_terminal_locked 与 td_task_cancel
//     内）按 bridge_registered 标志摘除该任务的全部桥条目，与
//     registry_registered 注销同款；活动销毁时（td_on_destroy 路径）
//     该 handle 的全部桥等待者以通用码 1 失败并摘除，其它 handle
//     的等待者不受影响；只管桥表，不管权限/TTS 任务。
//   td_bridge_complete(handle, event_no, pack)：E4 完成点（设计稿
//     §5.4/§5.5；决策 S4-E3 (a)、S4-E6 (a)；E7 成对事件；桥第二批
//     §7 三类匹配 + 第二成功事件）：按 (handle, event_no) 快照全部匹
//     配等待者，逐个完成并摘除（一次性），返回完成数（成功与失败都计
//     入——失败的等待者同样有恢复段待排空）。匹配分三类：广播须 filter
//     内容比对（空/NULL 动作不匹配——E3 已定规则）；获得返回数据须
//     filter_int 与到来的请求码（pack[0]）相等；网页加载进度须到来的
//     进度（pack[1]）≥ filter_int（未达则条目保留、不完成）。成功事
//     件（event_no 与条目的 success_event 或 alt_success_event 相等，
//     如进度配对的完毕 10）按 result_kind 调 E5 构造器完成任务；失
//     败事件（event_no 与条目的 fail_event 相等，如网页加载失败 11）
//     以失败完成任务：错误码取失败事件的错误码参数（pack[1]，原样透
//     传，不映射，R-E7），错误信息取描述参数（pack[2]）；失败事件号
//     为空（0）的条目只响应成功事件。已终态任务跳过并摘除（§6.1 懒
//     性防线）。结果按 result_kind 调 E5 构造器（单字段直接位模式）；
//     完成只入队不执行段，排空由调用点（td_event_fire）条件触发——本
//     函数内绝不排空（R-E2 两段分离）。
//   td_bridge_next_key_down / _key_up / _touch_down / _touch_up /
//     _broadcast / _page_finished / _tts_stop：7 个桥入口（每桥方法
//     一个 C 入口，入口即知事件号与结果种别；设计稿 §3.3，与
//     td_request_permission_task 同款顺序）：建占位任务（归属按
//     S4-C3 (a1) 以调用点当前线程为准）→ 登记进桥表（满 → 任务立即
//     以通用码 1 失败，返回任务）→ 广播桥查动作是否已注册接收器
//     （td_receiver_lookup；未注册 → 摘除条目、任务立即以通用码 1
//     失败，返回任务）→ 返回任务。handle 为 NULL 时返回 NULL（不建
//     任务；C9 同款）。下一次网页加载完毕 登记时 fail_event 置
//     TD_EVENT_PAGE_ERROR（E7 成对事件），其余 6 个入口的 fail_event
//     为空（0）。完成路径是 E4 的事：本项入口内不写完成逻辑。
//   td_test_reset_bridge()：测试专用复位：清空桥表（并清各任务的
//     bridge_registered 标志）；不碰 td_task_registry。
#define TD_BRIDGE_TABLE_MAX 32
typedef enum {
  TD_BRIDGE_RESULT_INT = 1,       // 按键按下/抬起：结果即按键码（整数）
  TD_BRIDGE_RESULT_TOUCH = 2,     // 触摸按下/抬起：触摸结果（E5 构造）
  TD_BRIDGE_RESULT_BROADCAST = 3, // 获得广播：广播结果（E5 构造）
  TD_BRIDGE_RESULT_TEXT = 4,      // 网页加载完毕：结果即网址（文本）；
                                  // 语音朗读停止：结果即话语编号（文本）
  // 桥第二批（设计稿 stage4/STAGE4-BRIDGE-BATCH2-DESIGN.md §3.2/
  // §3.5）：新结果种别。构造器与布局常量是 B2-E5 的事；此处只定种别
  // 值（B2-E3 的桥表匹配与 B2-E4 的新入口须用）。
  TD_BRIDGE_RESULT_ACTIVITY_RESULT = 5,  // 获得返回数据：返回数据结果
  TD_BRIDGE_RESULT_OVERLAY_TOUCH = 6,    // 悬浮窗触摸：悬浮窗触摸结果
  TD_BRIDGE_RESULT_PROGRESS = 7          // 网页加载进度：网页加载进度
} TdBridgeResultKind;
int td_bridge_register(void* handle, int32_t event_no,
                       const TdString* filter, void* task,
                       int32_t result_kind, int32_t fail_event_no,
                       int32_t filter_int, int32_t alt_success_event);
void* td_bridge_lookup(void* handle, int32_t event_no,
                       const TdString* filter);
void td_bridge_remove_task(void* task);
int td_bridge_complete(void* handle, int32_t event_no, void* args);
void* td_bridge_next_key_down(void* handle, int32_t deadline_ms);
void* td_bridge_next_key_up(void* handle, int32_t deadline_ms);
void* td_bridge_next_touch_down(void* handle, int32_t deadline_ms);
void* td_bridge_next_touch_up(void* handle, int32_t deadline_ms);
void* td_bridge_next_broadcast(void* handle, const TdString* action,
                               int32_t deadline_ms);
void* td_bridge_next_page_finished(void* handle, int32_t deadline_ms);
void* td_bridge_next_tts_stop(void* handle, int32_t deadline_ms);
void* td_bridge_next_activity_result(void* handle, void* intent,
                                     int32_t request_code,
                                     int32_t deadline_ms);
void* td_bridge_next_overlay_touch(void* handle, int32_t deadline_ms);
void* td_bridge_next_tts_ready(void* handle, int32_t deadline_ms);
void* td_bridge_next_page_progress(void* handle, int32_t target,
                                   int32_t deadline_ms);
void td_test_reset_bridge(void);
int td_test_timer_started(void);
void td_test_reset_timer(void);

// 第 4 阶段 E5：事件 → 任务桥——结果构造（设计稿 §3.2/§5.3；决策
// S4-E1 (a)；布局冻结契约见 DEVIATIONS.md D-78）。
//
// 布局已冻结（与 stdlib/桥接.t 的头注释一致；字段顺序与类型一经定稿
// 不得改，否则运行时构造与编译器布局错位）：
//   触摸结果：虚表 @0、x @8（整数）、y @12（整数）、对象大小 16；
//   广播结果：虚表 @0、动作 @8（文本）、意图 @16（Intent）、对象大小 24。
// D-INT-105 订正：触摸结果 的 y 是 @12 不是 @16、大小是 16 不是 24——
// 整数 是 I32（4 字节），编译器布局为 x @8、y @12（layout_for：偏移从 8
// 起、逐字段 align_up + type_size_bytes；I32 对齐/大小均为 4）。旧常量
// 按 int64 排布（y @16、大小 24），运行时把 y 写到 @16，编译器在 #12
// 读到的是 x 那个 int64 的高 32 位、小正数恒为 0，致 结果.y 恒为 0。
// 构造器照 td_permission_result_new 先例（D-69）：td_alloc + 按已知
// 布局常量填字段，对象永生、虚表 NULL（结果类无方法，字段访问不读虚表）。
// 单字段事件不构造对象：td_bridge_result_key / td_bridge_result_page
// 只返回 int64 位模式本身（按键码 / 网址指针），由 E4 的完成点经
// td_task_complete_with_result 完成（与 td_task_dispatch_permission_result
// 同款）。广播结果.意图 是分发时 JNI 局部引用原样进槽（帧内有效，见 D-78）。
#define TD_TOUCH_RESULT_SIZE 16
#define TD_TOUCH_RESULT_X_OFF 8
#define TD_TOUCH_RESULT_Y_OFF 12
#define TD_BROADCAST_RESULT_SIZE 24
#define TD_BROADCAST_RESULT_ACTION_OFF 8
#define TD_BROADCAST_RESULT_INTENT_OFF 16
// 桥第二批 B2-E5：3 个新结果类的冻结布局（设计稿 §3.2；与 stdlib/桥接.t
// 的类声明一一对应。虚表 @0 留 NULL；整数 是 I32；指针字段 8 字节对齐。
// 注意：设计表写的大小是字段末端（紧排）；后端 layout_for 按 8 字节对齐
// 算出的 object_size 对两类 20 字节的类是 24（见 DEVIATIONS 桥第二批条目）。
// 两类大小共存安全：字段访问不越过 20，运行时构造的对象永不由编译器
// 分配/拷贝，故 TD_*_SIZE 按设计表取 20/20/32）。
#define TD_ACTIVITY_RESULT_SIZE 32
#define TD_ACTIVITY_RESULT_REQUEST_CODE_OFF 8
#define TD_ACTIVITY_RESULT_RESULT_CODE_OFF 12
#define TD_ACTIVITY_RESULT_DATA_OFF 16
#define TD_ACTIVITY_RESULT_INTENT_OFF 24
#define TD_OVERLAY_TOUCH_RESULT_SIZE 20
#define TD_OVERLAY_TOUCH_RESULT_ACTION_OFF 8
#define TD_OVERLAY_TOUCH_RESULT_X_OFF 12
#define TD_OVERLAY_TOUCH_RESULT_Y_OFF 16
#define TD_PROGRESS_RESULT_SIZE 20
#define TD_PROGRESS_RESULT_URL_OFF 8
#define TD_PROGRESS_RESULT_PROGRESS_OFF 16
int64_t td_bridge_result_key(int64_t code);
void* td_bridge_result_touch(int64_t x, int64_t y);
void* td_bridge_result_broadcast(const TdString* action, void* intent);
int64_t td_bridge_result_page(const TdString* url);
void* td_bridge_result_activity_result(int32_t request_code,
                                       int32_t result_code,
                                       const TdString* data, void* intent);
void* td_bridge_result_overlay_touch(int32_t action, int32_t x, int32_t y);
void* td_bridge_result_progress(const TdString* url, int32_t progress);

// 权限结果 对象布局（stdlib/权限.t 的类 权限结果；§4.4 对象布局：
// 虚表指针 @0、字段按声明顺序顺排、大小补齐到 8）：
//   已授予 @8 (1 字节逻辑型)、永久拒绝 @9 (1 字节逻辑型)、对象大小 16。
// 运行时在分发时按此布局构造结果对象（td_alloc + 填两字段）；虚表
// 指针留 NULL（权限结果 无方法，字段访问不读虚表；`属于`/虚调用会
// 因虚表为空而失败/陷阱，见 D-69——属已知局限，不静默错读）。
#define TD_PERMISSION_RESULT_SIZE 16
#define TD_PERMISSION_RESULT_GRANTED_OFF 8
#define TD_PERMISSION_RESULT_PERMANENT_OFF 9

//   td_request_permission_task(handle, permission, event_no,
//     request_code) -> 任务<权限结果>：任务形态的权限申请（与事件形态
//     td_request_permission 同一请求路径，见 td_runtime.c 内联注释）：
//     建占位任务 + 登记（句柄 = 请求码）+ 发起申请。已授予时任务立即
//     以 {已授予: 真, 永久拒绝: 假} 完成（事件同步触发，不变）；申请已
//     发出时任务挂起，结果经 td_task_dispatch_permission_result 到达；
//     申请发不出去（无 JNIEnv/activity、请求表满、JNI 失败）时任务立即
//     以通用码 1 失败（不静默挂起）。handle/permission 为 NULL 时返回
//     NULL（不建任务）。
//   td_task_dispatch_permission_result(request_code, granted,
//     permanent)：权限回调的分发器（td_on_permission_result 在触发事件
//     后调）：按请求码查登记表，查到 → 构造 权限结果 并以值完成任务
//     （拒绝/永久拒绝不算失败，见上）；查不到 → 打日志丢弃。分发后若
//     调用线程是 UI 线程，同步排空 UI 恢复队列（D-70：Activity 载体
//     无 ALooper，恢复只入队不唤醒；权限回调由 Android 在 UI 线程投递，
//     故回调线程上排空即在 UI 线程上执行；非 UI 线程到达时不排空，
//     队列留待 looper/C13 的 post 机制——第 4 阶段 C13 订正：post 机制
//     不在 C13 范围，未做，见 DEVIATIONS.md D-73 末段）。
void* td_request_permission_task(void* handle, const TdString* permission,
                                int32_t event_no, int32_t request_code);
void td_task_dispatch_permission_result(int32_t request_code,
                                       int32_t granted, int32_t permanent);

// 第 4 阶段 C10：平台任务形态——TTS（设计稿 §8.3、§9.2；决策
// S4-C2 (b1)；运行时契约见 DEVIATIONS.md D-72）。
//
//   td_tts_speak_task(tts_obj, text) -> 任务<空>：任务形态的朗读
//     （TextToSpeech.朗读(话语) 的内置实现；操作数 [接收者, 话语]，
//     无事件号/请求码）。先建占位任务，再按就绪状态分流：未就绪时
//     任务立即失败（错误码取就绪失败码——最近一次 onInit 的状态码，
//     如 -1；onInit 从未到达时取通用码 1），不挂起、不调 speak；已
//     就绪时分配朗读序号并登记（句柄 = 朗读序号，见下）、以话语编号
//     "td-tts-<序号>" 调 speak(QUEUE_FLUSH)，任务挂起，结果经
//     td_task_dispatch_tts_done/error 到达。speak 调不出去（无
//     JNIEnv、GetMethodID/GetObjectClass 失败、NewStringUTF 失败、
//     JNI 异常）或 speak 返回非 0（ERROR）时任务立即失败：JNI 失败
//     取通用码 1，speak 返回值取其本身（TTS 侧状态码）。tts_obj /
//     text 为 NULL 时返回 NULL（不建任务）。
//   朗读序号（句柄）：进程内单调递增的 int64，从
//     TD_TASK_HANDLE_TTS_BASE 起（D-INT-104：此基址与权限请求码
//     段分开，见上 C9 块；0 保留作“非任务话语编号”）；登记表复用
//     C9 的 td_task_registry（句柄 → 任务指针），满或重复时登记
//     失败、任务立即以通用码 1 失败（不静默挂死，同 D-71）。话语
//     编号前缀 "td-tts-" 是运行时与载体之间的私有约定：事件形态
//     的用户自定编号（如 "u1"）不带此前缀，只走事件、不分发任务。
//   td_task_dispatch_tts_done(utterance_seq)：语音朗读完成的分发器
//     （td_on_tts_done 在触发事件后调）：按朗读序号查登记表，查到
//     → 任务以空完成；查不到 → 打日志丢弃。分发后若调用线程是 UI
//     线程，同步排空 UI 恢复队列（D-70 方案 (ii) 同款；TTS 回调由
//     Android 在 Binder 线程投递——非 UI 线程到达时不排空，队列留
//     待 looper/C13 的 post 机制——第 4 阶段 C13 订正：post 机制不在
//     C13 范围，未做，见 DEVIATIONS.md D-73 末段）。
//   td_task_dispatch_tts_error(utterance_seq)：语音朗读失败的分发器
//     （td_on_tts_error 在触发事件后调）：查到 → 任务以通用码 1
//     失败（onError 的一参形态不带状态码，见 S4-C2 (b1)）；查不到
//     → 打日志丢弃；排空规则同上。
//   td_task_dispatch_tts_stop(utterance_seq)：语音朗读被停止的分发
//     器（td_on_tts_stop 调；D-INT-104）：Android 对已开始播放后被
//     停止/冲掉（QUEUE_FLUSH）的话语只发 onStop、不发 onDone——无
//     此分发时该话语的任务永挂起、登记条目永泄漏（32 槽满后全部任
//     务登记失败）。查到 → 任务以通用码 1 失败（未播完不是成功完
//     成，与 onError 同款）；查不到 → 打日志丢弃；排空规则同上。
//     无用户事件（stdlib 无 语音朗读停止 事件，见 D-77）。
//   就绪状态（g_td_tts_ready / g_td_tts_init_status）：由
//     td_on_tts_init 维护（状态 0 = 就绪，非 0 = 未就绪）；全局量，
//     与事件形态同款假设（单 TTS 实例；多实例时取最近一次 onInit）。
//   td_test_reset_tts()：测试专用复位（就绪状态清零、朗读序号复位
//     到 TD_TASK_HANDLE_TTS_BASE；不碰登记表——登记表由
//     td_test_reset_tasks 清）。
// TTS 登记句柄基址（D-INT-104）：朗读序号从此基址起分配，句柄 =
// 基址 + 序号；权限请求码是小整数，两段永不相交（见上 C9 块）。
// 2^60 留足序号空间（int64 远未溢出；话语编号 "td-tts-<序号>"
// 仍可完整解析，见 td_tts_task_seq_from_id 的溢出守卫）。
#define TD_TASK_HANDLE_TTS_BASE (1LL << 60)
void* td_tts_speak_task(void* tts_obj, const TdString* text);
void td_task_dispatch_tts_done(int64_t utterance_seq);
void td_task_dispatch_tts_error(int64_t utterance_seq);
void td_task_dispatch_tts_stop(int64_t utterance_seq);
void td_test_reset_tts(void);

// 第 4 阶段 B1-1：通知任务形态（设计稿 §3；决策 S4-B1-1 (a)、
// S4-B1-4 (a)、S4-B1-5 (a)、S4-B1-8 (a)；运行时契约见 DEVIATIONS.md
// D-81）。
//
//   td_notify_post_task(handle, title, body) -> 任务<空>：`活动` 上
//     `发送通知(标题: 文本, 正文: 文本)` 的内置实现（操作数 [接收者,
//     标题, 正文]；无事件号/请求码）。建平台任务 → 同步发送 → 成功
//     即以空完成（位模式 0）、失败即任务失败；不登记（无后续回调，
//     故不进 td_task_registry）。发送在调用线程执行，不另起线程、
//     不进工作池。失败码：-1 未授权（SDK >= 33 且
//     POST_NOTIFICATIONS 未授予；与取消码 -1 以任务状态区分，见
//     D-72 同款规则）、-2 频道未建（createNotificationChannel 调用
//     失败）、其余失败一律通用码 1。SDK < 33 时跳过权限检查直接发送
//     （API 26–32 无此运行时权限）；SDK 读不到时按 >= 33 处理
//     （fail-closed：多查一次权限）。固定默认渠道（id
//     tiedirect-default，名 通知，重要度 3，首次发送自动创建）与固定
//     通知 id 1（同 id 覆盖）；小图标为框架 drawable
//     android.R$drawable.ic_dialog_info（运行时 JNI 解析）；发送不自
//     动申请权限、不追踪点击。DEX 零改动（全走 JNI）。handle/title/
//     body 为 NULL 时返回 NULL（不建任务）。
void* td_notify_post_task(void* handle, const TdString* title,
                          const TdString* body);

// 第 4 阶段 C8：任务组（设计稿 §3.3、§12 C8 行；决策 S4-C4 (a)、
// S4-C12 (a1)+(b1)；运行时契约见 DEVIATIONS.md D-66）。
// 组对象本身是普通的 Tie 任务组 实例（运行时只取其指针作注册表键，
// 不解引用、不持有字段）；组状态（成员链表、首个非成功结果、待决的
// 全部完成任务）存在运行时侧的组注册表里，随进程永生、不释放
// （与任务对象本身不回收同款，见本节首注释）。
//   td_task_group_start(group, task)：把 task 登记进 group 跟踪
//     （task 须为一次异步调用新产生的任务；已有所属组的任务忽略，
//     跨组登记忽略并打日志）。task 已终态时按登记顺序记首个结果。
//   td_task_group_all_done(group) -> 任务<空>：新建一个无帧无入口的
//     状态占位任务（只承载终态，供 `等待` 登记；本身永不执行入口）。
//     每次调用新建一个；成员已全部终态（含空组）时立即按首个结果
//     完成，否则在最后一个成员终态时完成（成功 / 首个失败 / 已取消
//     三选一，见 D-66）。group 为 NULL 时返回 NULL。
//   td_task_group_cancel_all(group)：逐个 td_task_cancel 成员，只置
//     标志即返回、不等待（S4-C12 (a1)）；运行中段不受影响、跑完当前
//     段才停，等待者只在恢复点感知（见 D-66）。
void td_task_group_start(void* group, void* task);
void* td_task_group_all_done(void* group);
void td_task_group_cancel_all(void* group);

// 工作线程池（语义适配结绳 JVM_多线程.t 的 线程池 类固定池形态，
// 见 td_runtime.c；只取语义对照，不搬运 JVM 形态源码——D-C1）。
//   大小 = 在线 CPU 数（固定，不动态缩容）；线程惰性创建（首次投递时起）。
//   td_task_pool_size()：池大小（在线 CPU 数，[1, 64] 夹取；测不到时 4）。
//   td_task_pool_stop()：停止（JVM_多线程.t 的 停止固定线程池所有任务：
//     不再接受新投递，存量恢复跑完后线程退出）。
//   td_task_pool_wait_stopped()：等待完毕（JVM_多线程.t 的
//     等待固定线程池执行完毕：等存量跑完、线程退出并 join）。
//   td_task_pool_live_workers()：观测用：当前存活的工作线程数。
//   td_task_dedicated_live_count()：观测用：当前存活的独立线程数。
// 池停后又有投递时，恢复在投递线程内联执行（不复活池；停是关停路径，
// 正常运行期不停池）。
int32_t td_task_pool_size(void);
void td_task_pool_stop(void);
void td_task_pool_wait_stopped(void);
int32_t td_task_pool_live_workers(void);
int32_t td_task_dedicated_live_count(void);

// UI 恢复投递（S4-C15 (a)：复用 ALooper + 新增恢复队列 + eventfd 唤醒；
// D-75 H2 起 Activity 载体优先走 Handler.post，见 td_task_ui_wake；
// D-75 H3 起入队/排空遵守设计 §6.3 合并协议：g_td_ui_wake_pending
// 标志由队列锁保护，空→非空才 post，排空收尾持锁确认队空才清标志）。
//   td_task_drain_ui_resumes()：同步排空 UI 恢复队列（在调用线程上执行
//     各任务的入口函数），返回本次取走的节点数。Android 上由挂在 UI
//     looper 的 eventfd 回调自动调（NativeActivity），或由 Handler.post
//     到的 Activity.run() 经 td_on_ui_resume 调（Activity 载体，D-75
//     H2/H3）；宿主/无 looper 时由测试或宿主泵显式调。
//     td_task_ui_queue_depth() 为观测用：队列当前深度。
//   td_on_ui_resume()：D-75 H3 的 tick 入口（native 回调入口）——排空
//     队列，n>0 时打一条 info 日志 `task ui resume tick: drained <n>`
//     （n==0 不打；旧的 5 处同步排空点不打此行）。DEX 侧 run()/
//     nativeOnUiResume 与 .so 的 Java_* 转发桩是 H4 的事，见
//     td_runtime.c 里 td_on_ui_resume 的注释。
int32_t td_task_drain_ui_resumes(void);
int32_t td_task_ui_queue_depth(void);
void td_on_ui_resume(void);

// Test-only state reset: stop + join the pool (when started), drop the
// queued UI resumes, and forget the recorded UI thread + dedicated
// counter, so a later test in the same process starts from a clean
// scheduler. Never called by app code. Does NOT free live task objects
// (no GC; see the section header) and does NOT detach the calling
// thread's JNI env.
void td_test_reset_tasks(void);

// Test-only state reset: drop the single-receiver registration (table
// entry + held global ref) so a later test in the same process can
// register again. Never called by app code; it does NOT unregister
// from the system -- that is the onDestroy hook's job (D-INT-47).
void td_test_reset_receiver(void);

// Test-only state reset: forget the JavaVM/JNIEnv* and the JNI cache
// slots (simulates a fresh process in which JNI_OnLoad never ran, i.e.
// the NativeActivity load path, D-INT-41). Never called by app code.
void td_test_reset_jni(void);

// D-75 H2: Handler.post 的测试替身注入（设计 §9）。TdUiPostFn 与真
// 实现同签名：调用线程自己的 env、Handler、已缓存的 post 方法 id、
// Runnable（载体 Activity 实例）；返回 1 表已 post、0 表失败。
// 默认指真 JNI post；测试时指计数替身（只计调用次数、不真 post；
// drain 的执行仍由测试显式调）。NULL 恢复真实现。Never called by
// app code.
typedef int (*TdUiPostFn)(void* env, void* handler, void* post_mid,
                          void* runnable);
void td_test_set_ui_post_fn(TdUiPostFn fn);

// Test-only state reset: forget the activity-instance state (D-INT-80).
// Simulates a process in which no activity instance was ever
// installed, so a test can start from the pure Activity path
// (td_activity_init only, no ANativeActivity). Never called by app
// code.
void td_test_reset_activity(void);

// Test-only: open the test-log mirror in an explicit directory (host
// tests have no Context/filesDir; 第 2 件). Same truncate semantics
// as the device path. Close it with td_test_log_close when done.
// Never called by app code.
void td_test_log_init_with_dir(const char* dir);
void td_test_log_close(void);

#ifdef __cplusplus
}
#endif

#endif  // TIEDIRECT_TD_RUNTIME_H
