// test_runtime.c -- runtime unit tests (stage 2, W3+W4).
//
// Compiles test_runtime.c + src/runtime/td_runtime.c with host gcc
// -std=c17 -Wall -Wextra -Werror and runs the binary. The runtime is
// tested against a fake JNI (JavaVM/JNIEnv tables at exactly the slot
// indices td_runtime.c reads — verified against the host JDK jni.h),
// strong libandroid stubs (the runtime declares them weak on the
// host), and the 16 backend-emitted __td_jni_* .bss globals, which
// this file defines (a real backend object would define them).
//
// Order matters: test_jni_cache runs JNI_OnLoad once (the cache has
// a once-guard), test_input_pump installs the activity the forwarder
// tests need for the rationale call, and the request-table test runs
// last because it fills the 16-slot table.
//
// Usage: test_runtime   (prints "runtime: N passed, M failed")
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "runtime/td_jni_cache.h"
#include "runtime/td_runtime.h"

static int g_pass = 0;
static int g_fail = 0;

#define CHECK(c)                                       \
  do {                                                 \
    if (c) {                                           \
      ++g_pass;                                        \
    } else {                                           \
      ++g_fail;                                        \
      printf("FAIL line %d: %s\n", __LINE__, #c);      \
    }                                                  \
  } while (0)

// ---------------------------------------------------------------------------
// The 16 backend-emitted JNI cache slots (td_jni_cache.h): .bss pairs
// the backend emits for every module; the runtime fills them at
// JNI_OnLoad. Defined here because the test links no backend object.
// ---------------------------------------------------------------------------
void* __td_jni_class_0 = NULL;
void* __td_jni_method_0 = NULL;
void* __td_jni_class_1 = NULL;
void* __td_jni_method_1 = NULL;
void* __td_jni_class_2 = NULL;
void* __td_jni_method_2 = NULL;
void* __td_jni_class_3 = NULL;
void* __td_jni_method_3 = NULL;
void* __td_jni_class_4 = NULL;
void* __td_jni_method_4 = NULL;
void* __td_jni_class_5 = NULL;
void* __td_jni_method_5 = NULL;
void* __td_jni_class_6 = NULL;
void* __td_jni_method_6 = NULL;
void* __td_jni_class_7 = NULL;
void* __td_jni_method_7 = NULL;

// ---------------------------------------------------------------------------
// Fake JNI. The runtime indexes the JNIEnv* table directly
// (TD_JNI_FN), so this table must place each fake at the index
// td_runtime.c reads. Indices verified against the host JDK jni.h
// (struct JNINativeInterface_, counting reserved0..3 first):
// FindClass 6, ExceptionOccurred 15, ExceptionClear 17, NewGlobalRef
// 21, DeleteLocalRef 23, GetObjectClass 31, GetMethodID 33,
// CallObjectMethod 34 (the varargs form — the runtime calls it with
// no varargs for the no-arg getData/toString methods), CallBoolean
// 37 (varargs form, one String vararg), GetFieldID 94, SetLongField
// 110, GetStringUTFLength 168, GetStringUTFChars 169,
// ReleaseStringUTFChars 170, GetArrayLength 171,
// GetObjectArrayElement 173, GetIntArrayElements 187,
// ReleaseIntArrayElements 195. JavaVM: AttachCurrentThread 4,
// GetEnv 6.
// ---------------------------------------------------------------------------
static void* g_env_table[200];
static void* g_vm_table[8];

static char g_fake_class_obj;
static char g_fake_perm_jstr;
static char g_fake_intent_obj;
static char g_fake_uri_obj;
static char g_fake_uri_str;
static char g_fake_action_jstr;
static char g_fake_activity_obj;
static char g_fake_activity_class;

#define FAKE_CLASS_OBJ ((void*)&g_fake_class_obj)
#define FAKE_PERM_JSTR ((void*)&g_fake_perm_jstr)
#define FAKE_INTENT ((void*)&g_fake_intent_obj)
#define FAKE_URI ((void*)&g_fake_uri_obj)
#define FAKE_URI_STR ((void*)&g_fake_uri_str)
#define FAKE_ACTION_JSTR ((void*)&g_fake_action_jstr)
#define FAKE_ACTIVITY_OBJ ((void*)&g_fake_activity_obj)
#define FAKE_ACTIVITY_CLASS ((void*)&g_fake_activity_class)
#define FAKE_FIELD_ID ((void*)(uintptr_t)0x4001)

static const char* g_find_class_names[16];
static int g_find_class_count;
static const char* g_get_method_names[16];
static const char* g_get_method_sigs[16];
static int g_get_method_count;
static void* g_last_global_ref_input;
static int g_exception_pending;
static int g_exception_clear_count;
static int g_delete_local_ref_count;
static int g_call_object_count;
static int g_call_boolean_count;
static unsigned char g_call_boolean_ret = 1;
static void* g_call_boolean_arg;
static int32_t g_grant_elems[1] = {0};
static int g_release_int_array_count;
static int32_t g_release_int_array_mode = -1;
static int g_get_env_count;
static int g_attach_count;
static void* g_set_long_field_obj;
static void* g_set_long_field_id;
static int64_t g_set_long_field_value;
static int g_set_long_field_count;
static void* g_get_object_class_arg;
static const char* g_get_field_name;
static const char* g_get_field_sig;

static const char* fake_string_for(void* jstr) {
  if (jstr == FAKE_PERM_JSTR) return "android.permission.CAMERA";
  if (jstr == FAKE_URI_STR) return "content://x/y";
  if (jstr == FAKE_ACTION_JSTR) return "android.intent.action.BOOT_COMPLETED";
  return "";
}

static void* fake_find_class(void* env, const char* name) {
  (void)env;
  void* r = (void*)(uintptr_t)(0x1000 + g_find_class_count);
  g_find_class_names[g_find_class_count++] = name;
  return r;
}

static void* fake_new_global_ref(void* env, void* obj) {
  (void)env;
  g_last_global_ref_input = obj;
  return (void*)((uintptr_t)obj + 0x1000);
}

static void* fake_get_method_id(void* env, void* clazz, const char* name,
                                const char* sig) {
  (void)env;
  (void)clazz;
  void* r = (void*)(uintptr_t)(0x3000 + g_get_method_count);
  g_get_method_names[g_get_method_count] = name;
  g_get_method_sigs[g_get_method_count] = sig;
  ++g_get_method_count;
  return r;
}

static void* fake_get_object_class(void* env, void* obj) {
  (void)env;
  g_get_object_class_arg = obj;
  return FAKE_ACTIVITY_CLASS;
}

static void* fake_get_field_id(void* env, void* clazz, const char* name,
                               const char* sig) {
  (void)env;
  (void)clazz;
  g_get_field_name = name;
  g_get_field_sig = sig;
  return FAKE_FIELD_ID;
}

static void fake_set_long_field(void* env, void* obj, void* field,
                                int64_t value) {
  (void)env;
  g_set_long_field_obj = obj;
  g_set_long_field_id = field;
  g_set_long_field_value = value;
  ++g_set_long_field_count;
}

static void* fake_exception_occurred(void* env) {
  (void)env;
  return g_exception_pending ? (void*)1 : NULL;
}

static void fake_exception_clear(void* env) {
  (void)env;
  g_exception_pending = 0;
  ++g_exception_clear_count;
}

static void fake_delete_local_ref(void* env, void* obj) {
  (void)env;
  (void)obj;
  ++g_delete_local_ref_count;
}

static int32_t fake_get_array_length(void* env, void* array) {
  (void)env;
  (void)array;
  return 1;
}

static void* fake_get_object_array_element(void* env, void* array,
                                           int32_t index) {
  (void)env;
  (void)array;
  (void)index;
  return FAKE_PERM_JSTR;
}

static int32_t* fake_get_int_array_elements(void* env, void* array,
                                            unsigned char* is_copy) {
  (void)env;
  (void)array;
  (void)is_copy;
  return g_grant_elems;
}

static void fake_release_int_array_elements(void* env, void* array,
                                            int32_t* elems, int32_t mode) {
  (void)env;
  (void)array;
  (void)elems;
  g_release_int_array_mode = mode;
  ++g_release_int_array_count;
}

static void* fake_call_object_method(void* env, void* obj, void* method) {
  (void)env;
  (void)obj;
  ++g_call_object_count;
  if (method == (void*)(uintptr_t)0x3005) return FAKE_URI;  // getData
  if (method == (void*)(uintptr_t)0x3006) return FAKE_URI_STR;  // toString
  return NULL;
}

static unsigned char fake_call_boolean_method(void* env, void* obj,
                                             void* method, void* arg) {
  (void)env;
  (void)obj;
  (void)method;
  ++g_call_boolean_count;
  g_call_boolean_arg = arg;
  return g_call_boolean_ret;
}

static int32_t fake_get_string_utf_length(void* env, void* jstr) {
  (void)env;
  return (int32_t)strlen(fake_string_for(jstr));
}

static const char* fake_get_string_utf_chars(void* env, void* jstr,
                                             unsigned char* is_copy) {
  (void)env;
  (void)is_copy;
  return fake_string_for(jstr);
}

static void fake_release_string_utf_chars(void* env, void* jstr,
                                          const char* chars) {
  (void)env;
  (void)jstr;
  (void)chars;
}

static int32_t fake_get_env(void* vm, void** env, int32_t version) {
  (void)vm;
  (void)version;
  ++g_get_env_count;
  *env = g_env_table;
  return 0;  // JNI_OK
}

static int32_t fake_attach(void* vm, void** env, void* args) {
  (void)vm;
  (void)args;
  ++g_attach_count;
  *env = g_env_table;
  return 0;
}

static void setup_fake_jni(void) {
  memset(g_env_table, 0, sizeof(g_env_table));
  g_env_table[6] = fake_find_class;
  g_env_table[15] = fake_exception_occurred;
  g_env_table[17] = fake_exception_clear;
  g_env_table[21] = fake_new_global_ref;
  g_env_table[23] = fake_delete_local_ref;
  g_env_table[31] = fake_get_object_class;
  g_env_table[33] = fake_get_method_id;
  g_env_table[34] = fake_call_object_method;
  g_env_table[37] = fake_call_boolean_method;
  g_env_table[94] = fake_get_field_id;
  g_env_table[110] = fake_set_long_field;
  g_env_table[168] = fake_get_string_utf_length;
  g_env_table[169] = fake_get_string_utf_chars;
  g_env_table[170] = fake_release_string_utf_chars;
  g_env_table[171] = fake_get_array_length;
  g_env_table[173] = fake_get_object_array_element;
  g_env_table[187] = fake_get_int_array_elements;
  g_env_table[195] = fake_release_int_array_elements;
  memset(g_vm_table, 0, sizeof(g_vm_table));
  g_vm_table[4] = fake_attach;
  g_vm_table[6] = fake_get_env;
}

// ---------------------------------------------------------------------------
// Strong libandroid stubs (override the runtime's weak declarations).
// Field order of the two structs is copied from td_runtime.c's host
// stand-ins (which copy the NDK headers).
// ---------------------------------------------------------------------------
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

typedef struct FakeEvent {
  int32_t type;  // 1 = key, 2 = motion
  int32_t action;
  int32_t code;
} FakeEvent;

static char g_fake_looper_obj;
static char g_fake_queue_obj;
#define FAKE_LOOPER ((void*)&g_fake_looper_obj)
#define FAKE_QUEUE ((void*)&g_fake_queue_obj)

static int g_for_thread_count;
static int g_prepare_count;
static int g_prepare_arg = -1;
static int g_attach_count;
static void* g_attach_queue;
static void* g_attach_looper;
static int g_attach_ident = -1;
static void* g_attach_cb;
static void* g_attach_data = (void*)(uintptr_t)0x7777;
static int g_detach_count;
static void* g_detach_queue;
static FakeEvent* g_event_script[8];
static int g_event_script_len;
static int g_event_script_pos;
static int g_predispatch_ret;
static int g_finish_event_count;
static void* g_finish_event_ev;
static int g_finish_event_handled = -1;
static int g_activity_finish_count;
static void* g_activity_finish_arg;

ALooper* ALooper_forThread(void) {
  ++g_for_thread_count;
  return NULL;  // force the ALooper_prepare path
}

ALooper* ALooper_prepare(int opts) {
  ++g_prepare_count;
  g_prepare_arg = opts;
  return (ALooper*)FAKE_LOOPER;
}

void AInputQueue_attachLooper(AInputQueue* queue, ALooper* looper, int ident,
                              int (*callback)(int fd, int events, void* data),
                              void* data) {
  ++g_attach_count;
  g_attach_queue = queue;
  g_attach_looper = looper;
  g_attach_ident = ident;
  g_attach_cb = (void*)callback;
  g_attach_data = data;
}

void AInputQueue_detachLooper(AInputQueue* queue) {
  ++g_detach_count;
  g_detach_queue = queue;
}

int32_t AInputQueue_getEvent(AInputQueue* queue, AInputEvent** outEvent) {
  (void)queue;
  if (g_event_script_pos < g_event_script_len) {
    *outEvent = (AInputEvent*)g_event_script[g_event_script_pos++];
    return 0;
  }
  return -1;
}

int32_t AInputQueue_preDispatchEvent(AInputQueue* queue, AInputEvent* event) {
  (void)queue;
  (void)event;
  return g_predispatch_ret;
}

void AInputQueue_finishEvent(AInputQueue* queue, AInputEvent* event,
                             int handled) {
  (void)queue;
  ++g_finish_event_count;
  g_finish_event_ev = event;
  g_finish_event_handled = handled;
}

int32_t AInputEvent_getType(const AInputEvent* event) {
  return ((const FakeEvent*)event)->type;
}

int32_t AKeyEvent_getAction(const AInputEvent* event) {
  return ((const FakeEvent*)event)->action;
}

int32_t AKeyEvent_getKeyCode(const AInputEvent* event) {
  return ((const FakeEvent*)event)->code;
}

void ANativeActivity_finish(ANativeActivity* activity) {
  ++g_activity_finish_count;
  g_activity_finish_arg = activity;
}

// ---------------------------------------------------------------------------
// Dispatcher (W4).
// ---------------------------------------------------------------------------
static void* g_h_handle;
static int64_t g_h_args[7];
static int g_h_calls;

static int64_t handler_record(void* h, int64_t a0, int64_t a1, int64_t a2,
                              int64_t a3, int64_t a4, int64_t a5,
                              int64_t a6) {
  g_h_handle = h;
  g_h_args[0] = a0;
  g_h_args[1] = a1;
  g_h_args[2] = a2;
  g_h_args[3] = a3;
  g_h_args[4] = a4;
  g_h_args[5] = a5;
  g_h_args[6] = a6;
  ++g_h_calls;
  return a0 + a1;
}

static int64_t handler_11(void* h, int64_t a0, int64_t a1, int64_t a2,
                          int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
  (void)h;
  (void)a0;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  return 11;
}

static int64_t handler_22(void* h, int64_t a0, int64_t a1, int64_t a2,
                          int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
  (void)h;
  (void)a0;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  return 22;
}

static TdString make_class_name(const char* name) {
  TdString s;
  s.vtable = NULL;
  s.len = (int64_t)strlen(name);
  s.data = name;
  return s;
}

static TdArray* make_pack(int64_t count, const int64_t* values) {
  TdArray* pack = td_array_new(8, count);
  if (count > 0) {
    memcpy(pack->elems, values, (size_t)(count * 8));
  }
  return pack;
}

static void test_dispatcher(void) {
  static char h1_obj;
  static char h2_obj;
  void* h1 = &h1_obj;
  void* h2 = &h2_obj;
  TdString cls_a = make_class_name("示例.应用.主窗口");
  TdString cls_b = make_class_name("示例.应用.按钮");

  // Fire with no registration: 0, no crash.
  CHECK(td_event_fire(h1, 1, NULL) == 0);
  CHECK(td_event_fire(NULL, 1, NULL) == 0);

  // 3-arg pack: handler sees the args, returns their sum.
  td_event_register(h1, &cls_a, 1, (void*)handler_record);
  int64_t vals[3] = {10, 20, 30};
  TdArray* pack = make_pack(3, vals);
  g_h_calls = 0;
  CHECK(td_event_fire(h1, 1, pack) == 30);
  CHECK(g_h_calls == 1);
  CHECK(g_h_handle == h1);
  CHECK(g_h_args[0] == 10 && g_h_args[1] == 20 && g_h_args[2] == 30);
  CHECK(g_h_args[3] == 0 && g_h_args[4] == 0 && g_h_args[5] == 0 &&
        g_h_args[6] == 0);

  // NULL pack: all args zero.
  g_h_calls = 0;
  CHECK(td_event_fire(h1, 1, NULL) == 0);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[0] == 0 && g_h_args[6] == 0);

  // More than 7 args: only the first 7 reach the handler.
  int64_t many[9] = {1, 2, 3, 4, 5, 6, 7, 8, 9};
  TdArray* pack9 = make_pack(9, many);
  g_h_calls = 0;
  CHECK(td_event_fire(h1, 1, pack9) == 3);
  CHECK(g_h_args[6] == 7);

  // Upsert: same (handle, class, event) replaces the handler.
  td_event_register(h1, &cls_a, 1, (void*)handler_11);
  CHECK(td_event_fire(h1, 1, NULL) == 11);
  td_event_register(h1, &cls_a, 1, (void*)handler_22);
  CHECK(td_event_fire(h1, 1, NULL) == 22);

  // Last-wins across classes sharing (handle, event_no): the
  // derived-class registration fires, not the base-class one.
  td_event_register(h1, &cls_a, 2, (void*)handler_11);
  td_event_register(h1, &cls_b, 2, (void*)handler_22);
  CHECK(td_event_fire(h1, 2, NULL) == 22);

  // A different handle is a different subscription.
  td_event_register(h2, &cls_a, 1, (void*)handler_11);
  CHECK(td_event_fire(h2, 1, NULL) == 11);
  CHECK(td_event_fire(h1, 1, NULL) == 22);

  // Null handle / null handler registrations are ignored.
  td_event_register(NULL, &cls_a, 9, (void*)handler_11);
  td_event_register(h1, &cls_a, 9, NULL);
  CHECK(td_event_fire(h1, 9, NULL) == 0);
}

// ---------------------------------------------------------------------------
// JNI cache (W3, D-BE-12).
// ---------------------------------------------------------------------------
static void test_jni_cache(void) {
  setup_fake_jni();
  CHECK(JNI_OnLoad(g_vm_table, NULL) == 0x00010006);
  CHECK(g_get_env_count == 1);
  CHECK(g_attach_count == 0);  // GetEnv succeeded; no attach needed

  static const char* kClasses[8] = {
      "android/app/Activity", "android/content/Context",
      "android/app/Activity", "android/content/Context",
      "android/content/Intent", "android/content/Intent",
      "android/net/Uri", "android/content/IntentFilter"};
  static const char* kMethods[8] = {
      "requestPermissions", "checkSelfPermission",
      "shouldShowRequestPermissionRationale", "registerReceiver",
      "getAction", "getData", "toString", "<init>"};
  static const char* kSigs[8] = {
      "([Ljava/lang/String;I)V", "(Ljava/lang/String;)I",
      "(Ljava/lang/String;)Z",
      "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)"
      "Landroid/content/Intent;",
      "()Ljava/lang/String;", "()Landroid/net/Uri;",
      "()Ljava/lang/String;", "(Ljava/lang/String;)V"};
  CHECK(g_find_class_count == 8);
  CHECK(g_get_method_count == 8);
  for (int i = 0; i < 8; ++i) {
    CHECK(g_find_class_names[i] != NULL &&
          strcmp(g_find_class_names[i], kClasses[i]) == 0);
    CHECK(g_get_method_names[i] != NULL &&
          strcmp(g_get_method_names[i], kMethods[i]) == 0);
    CHECK(g_get_method_sigs[i] != NULL &&
          strcmp(g_get_method_sigs[i], kSigs[i]) == 0);
    CHECK(td_jni_cached_class(i) == (void*)(uintptr_t)(0x2000 + i));
    CHECK(td_jni_cached_method(i) == (void*)(uintptr_t)(0x3000 + i));
  }
  CHECK(td_jni_cached_class(-1) == NULL);
  CHECK(td_jni_cached_class(8) == NULL);
  CHECK(td_jni_cached_method(8) == NULL);
  CHECK(td_last_jni_error() == 0);
}

// ---------------------------------------------------------------------------
// Input pump (W3, D-INT-26).
// ---------------------------------------------------------------------------
static ANativeActivityCallbacks g_fake_callbacks;
static ANativeActivity g_fake_activity;

static void test_input_pump(void) {
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;

  // NULL activity is a no-op; otherwise td_input_init installs the
  // queue callbacks (idempotently — the wrapper does the same).
  td_input_init(NULL);
  CHECK(g_fake_callbacks.onInputQueueCreated == NULL);
  td_input_init(&g_fake_activity);
  CHECK(g_fake_callbacks.onInputQueueCreated == td_on_input_queue_created);
  CHECK(g_fake_callbacks.onInputQueueDestroyed ==
        td_on_input_queue_destroyed);
  td_input_init(&g_fake_activity);  // second init: same pair
  CHECK(g_fake_callbacks.onInputQueueCreated == td_on_input_queue_created);

  // Queue created: forThread (NULL) -> prepare(1) -> attachLooper.
  td_on_input_queue_created(&g_fake_activity, FAKE_QUEUE);
  CHECK(g_for_thread_count == 1);
  CHECK(g_prepare_count == 1);
  CHECK(g_prepare_arg == 1);
  CHECK(g_attach_count == 1);
  CHECK(g_attach_queue == FAKE_QUEUE);
  CHECK(g_attach_looper == FAKE_LOOPER);
  CHECK(g_attach_ident == 1);
  CHECK(g_attach_cb == (void*)td_on_input);
  CHECK(g_attach_data == NULL);

  // BACK down -> finish once, event finished consumed.
  static FakeEvent back_down = {1, 0, 4};
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_predispatch_ret = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 1);
  CHECK(g_activity_finish_arg == &g_fake_activity);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_ev == &back_down);
  CHECK(g_finish_event_handled == 1);

  // Second BACK down: the guard holds — finish is not called again,
  // but the event is still finished consumed.
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 1);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // BACK up, another key, and motion: no finish, finished unconsumed.
  static FakeEvent back_up = {1, 1, 4};
  static FakeEvent other_key = {1, 0, 66};
  static FakeEvent motion = {2, 0, 0};
  g_event_script[0] = &back_up;
  g_event_script[1] = &other_key;
  g_event_script[2] = &motion;
  g_event_script_len = 3;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 1);
  CHECK(g_finish_event_count == 3);
  CHECK(g_finish_event_handled == 0);

  // Pre-dispatched event: skipped without finishEvent.
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_predispatch_ret = 1;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 1);  // not finished again
  CHECK(g_finish_event_count == 0);
  g_predispatch_ret = 0;

  // Queue destroyed: detach; the pump then no-ops.
  td_on_input_queue_destroyed(&g_fake_activity, FAKE_QUEUE);
  CHECK(g_detach_count == 1);
  CHECK(g_detach_queue == FAKE_QUEUE);
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 1);

  // td_set_activity_handle publishes the handle and best-effort
  // writes the carrier mNativeHandle field via JNI.
  static char handle_obj;
  void* handle = &handle_obj;
  g_set_long_field_count = 0;
  td_set_activity_handle(handle);
  CHECK(td_activity_handle() == handle);
  CHECK(g_get_object_class_arg == FAKE_ACTIVITY_OBJ);
  CHECK(g_get_field_name != NULL &&
        strcmp(g_get_field_name, "mNativeHandle") == 0);
  CHECK(g_get_field_sig != NULL && strcmp(g_get_field_sig, "J") == 0);
  CHECK(g_set_long_field_count == 1);
  CHECK(g_set_long_field_obj == FAKE_ACTIVITY_OBJ);
  CHECK(g_set_long_field_id == FAKE_FIELD_ID);
  CHECK(g_set_long_field_value == (int64_t)(intptr_t)handle);
}

// ---------------------------------------------------------------------------
// Java->native forwarders (W3, §2.3) + request/receiver tables.
// ---------------------------------------------------------------------------
static void test_forwarders(void) {
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_env_table;

  // Broadcast with no receiver: logged and dropped, no fire.
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_ACTION_JSTR);
  CHECK(g_h_calls == 0);

  // Permission granted: fire (handle, event 5) with
  // (perm text, granted=1, permanent=0).
  TdString cls = make_class_name("示例.应用.主窗口");
  td_event_register(h1, &cls, 5, (void*)handler_record);
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 7, h1, 5) == 1);
  g_grant_elems[0] = 0;  // PERMISSION_GRANTED
  g_call_boolean_count = 0;
  g_h_calls = 0;
  td_on_permission_result(env, NULL, 0, 7, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 1);
  CHECK(g_call_boolean_count == 0);  // no rationale call when granted
  TdString* perm_text = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(perm_text != NULL);
  CHECK(perm_text->len == 25);  // "android.permission.CAMERA"
  CHECK(perm_text->data != NULL &&
        strcmp(perm_text->data, "android.permission.CAMERA") == 0);
  CHECK(g_h_args[1] == 1);
  CHECK(g_h_args[2] == 0);
  CHECK(g_release_int_array_count == 1);
  CHECK(g_release_int_array_mode == 2);  // JNI_ABORT
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 7, &lookup_handle,
                          &lookup_event) == 0);  // consumed

  // Permission denied, rationale not shown -> permanent.
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 8, h1, 5) == 1);
  g_grant_elems[0] = -1;  // PERMISSION_DENIED
  g_call_boolean_ret = 0;  // shouldShow... == false
  g_call_boolean_count = 0;
  g_h_calls = 0;
  td_on_permission_result(env, NULL, 0, 8, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 1);
  CHECK(g_call_boolean_count == 1);
  CHECK(g_call_boolean_arg == FAKE_PERM_JSTR);
  CHECK(g_h_args[1] == 0);
  CHECK(g_h_args[2] == 1);

  // Permission denied, rationale shown -> not permanent.
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 9, h1, 5) == 1);
  g_call_boolean_ret = 1;
  g_h_calls = 0;
  td_on_permission_result(env, NULL, 0, 9, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[1] == 0);
  CHECK(g_h_args[2] == 0);

  // Unknown request code: dropped, handler not fired.
  g_h_calls = 0;
  td_on_permission_result(env, NULL, 0, 99, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 0);

  // NULL env: no crash, no fire.
  g_h_calls = 0;
  td_on_permission_result(NULL, NULL, 0, 7, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 0);

  // Broadcast: fire (handle, event 9) with the action text.
  CHECK(td_receiver_register(h1, 9,
                             "android.intent.action.BOOT_COMPLETED") == 1);
  td_event_register(h1, &cls, 9, (void*)handler_record);
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_ACTION_JSTR);
  CHECK(g_h_calls == 1);
  TdString* action_text = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(action_text != NULL);
  CHECK(action_text->data != NULL &&
        strcmp(action_text->data,
               "android.intent.action.BOOT_COMPLETED") == 0);
  CHECK(td_receiver_lookup(&lookup_handle, &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 9);

  // Activity result: fire (handle, event 6) with
  // (request_code, result_code, data text from getData/toString).
  td_event_register(h1, &cls, 6, (void*)handler_record);
  CHECK(td_request_register(TD_REQUEST_ACTIVITY_RESULT, 3, h1, 6) == 1);
  g_call_object_count = 0;
  g_h_calls = 0;
  td_on_activity_result(env, NULL, 0, 3, -1, FAKE_INTENT);
  CHECK(g_h_calls == 1);
  CHECK(g_call_object_count == 2);  // getData, then toString
  CHECK(g_h_args[0] == 3);
  CHECK(g_h_args[1] == -1);
  TdString* data_text = (TdString*)(uintptr_t)g_h_args[2];
  CHECK(data_text != NULL);
  CHECK(data_text->data != NULL &&
        strcmp(data_text->data, "content://x/y") == 0);

  // Activity result with NULL data: data slot is NULL.
  CHECK(td_request_register(TD_REQUEST_ACTIVITY_RESULT, 4, h1, 6) == 1);
  g_h_calls = 0;
  td_on_activity_result(env, NULL, 0, 4, 0, NULL);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[2] == 0);

  // Unknown activity-result code: dropped.
  g_h_calls = 0;
  td_on_activity_result(env, NULL, 0, 99, 0, NULL);
  CHECK(g_h_calls == 0);
}

// Request table: update-in-place, lookup, remove, full -> 0.
static void test_request_table(void) {
  static char h_obj;
  void* h = &h_obj;
  void* out_h = NULL;
  int32_t out_ev = -1;
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 100, h, 1) == 1);
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 100, h, 2) == 1);
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 100, &out_h, &out_ev) == 1);
  CHECK(out_h == h && out_ev == 2);
  td_request_remove(TD_REQUEST_PERMISSION, 100);
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 100, &out_h, &out_ev) == 0);
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 101, NULL, 1) == 0);
  for (int i = 0; i < TD_REQUEST_MAX; ++i) {
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 200 + i, h, 1) == 1);
  }
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 999, h, 1) == 0);
}

int main(void) {
  test_dispatcher();
  test_jni_cache();
  test_input_pump();
  test_forwarders();
  test_request_table();
  printf("runtime: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail == 0 ? 0 : 1;
}
