// Fake JNI harness for D-INT-49 (run under qemu-aarch64, see
// tests/backend-aarch64/run_tests.py).
//
// The emitted $code call sequence (emit_jni_call) is executed against
// a fake JNIEnv whose GetStaticMethodID returns NULL -- the device
// behavior for the $code$0 probe (ART raises NoSuchMethodError and the
// probe returns NULL). The sequence must describe + clear the pending
// exception, set the last JNI error, and return WITHOUT calling
// CallStaticVoidMethodA (the old code called through the NULL mid and
// ART aborted the process: mid == null in CallStaticVoidMethodA).
//
// The fake JNIEnv* has the real ART shape (D-INT-44): the value is a
// pointer to a JNIEnvExt object whose first field is the function
// table pointer. Table entries are indexed by byte offset / 8, using
// the same offsets as jni_function_offset() (jni_calls.cpp).
//
// The .o under test (jni_null_mid.o, written by test_backend) also
// references the entry-wrapper runtime symbols; they are stubbed
// here because the harness never calls ANativeActivity_onCreate --
// only the test function td_TestJniNullMid() runs.
#include <stdio.h>
#include <stdlib.h>

static void* g_jni_table[256];
static void* g_env_obj[1];
static char g_fake_class_obj;
static char g_fake_global_ref_obj;

static int g_get_static_method_id_calls;
static int g_call_static_void_calls;
static int g_exception_describe_calls;
static int g_exception_clear_calls;
static int g_last_jni_error = -1;
static int g_pending_exception;

static void* fake_new_global_ref(void* env, void* obj) {
  (void)env;
  (void)obj;
  return &g_fake_global_ref_obj;
}

static void* fake_get_static_method_id(void* env, void* clazz,
                                       const char* name, const char* sig) {
  (void)env;
  (void)clazz;
  (void)name;
  (void)sig;
  ++g_get_static_method_id_calls;
  g_pending_exception = 1;  // ART throws NoSuchMethodError.
  return NULL;              // <-- the device behavior (D-INT-49).
}

static void fake_exception_describe(void* env) {
  (void)env;
  ++g_exception_describe_calls;
  printf("FAKE ExceptionDescribe: NoSuchMethodError $code$0\n");
}

static void fake_exception_clear(void* env) {
  (void)env;
  ++g_exception_clear_calls;
  g_pending_exception = 0;
}

static void* fake_exception_occurred(void* env) {
  (void)env;
  return g_pending_exception ? (void*)1 : NULL;
}

static void fake_call_static_void_method_a(void* env, void* clazz,
                                           void* mid, void* args) {
  (void)env;
  (void)clazz;
  (void)mid;
  (void)args;
  ++g_call_static_void_calls;  // Must stay 0 (D-INT-49).
  printf("FAKE CallStaticVoidMethodA CALLED (must not happen)\n");
}

static void init_fake_jni(void) {
  g_jni_table[120 / 8] = (void*)fake_exception_occurred;
  g_jni_table[128 / 8] = (void*)fake_exception_describe;
  g_jni_table[136 / 8] = (void*)fake_exception_clear;
  g_jni_table[168 / 8] = (void*)fake_new_global_ref;
  g_jni_table[904 / 8] = (void*)fake_get_static_method_id;
  g_jni_table[1144 / 8] = (void*)fake_call_static_void_method_a;
  g_env_obj[0] = g_jni_table;
}

// --- symbols the emitted code (and the entry wrapper) reference ---
void* td_jni_env(void) { return g_env_obj; }

void* td_jni_load_app_class(const char* dotted_name) {
  (void)dotted_name;
  return &g_fake_class_obj;
}

void td_set_last_jni_error(int code) { g_last_jni_error = code; }

// D-INT-90: the CallCode fail-path diagnostic. The real runtime logs
// it with the TieDirect tag; the fake prints it so the harness can
// assert the diagnostic fires when GetStaticMethodID returns NULL.
void td_log_code_call_fail(const char* method_name, int32_t reason) {
  printf("D-INT-90 DIAG code call %s failed reason %d\n",
         method_name != NULL ? method_name : "?", reason);
}

// D-INT-91: the CallCode fail-path exception capture. The real runtime
// describes + clears the pending exception, extracts its class name +
// message, and logs them with the TieDirect tag; the fake mimics the
// Describe+Clear (so the harness counts stay 1/1) and prints the
// diagnostic so the harness can assert it fires when
// GetStaticMethodID returns NULL.
static int g_code_call_exception_calls;
void td_log_code_call_exception(const char* method_name,
                                const char* descriptor) {
  printf("D-INT-91 DIAG code call %s %s exception: "
         "java.lang.NoSuchMethodError: (no message)\n",
         method_name != NULL ? method_name : "?",
         descriptor != NULL ? descriptor : "?");
  ++g_code_call_exception_calls;
  fake_exception_describe(NULL);
  fake_exception_clear(NULL);
}

// Entry-wrapper stubs (never called by this harness).
void td_input_init(void) {}
void td_set_activity_handle(void) {}
void* td_activity_handle(void) { return NULL; }
void* td_alloc(long size) {
  (void)size;
  return malloc(64);
}
void td_on_input_queue_created(void) {}
void td_on_input_queue_destroyed(void) {}

extern void td_TestJniNullMid(void);

int main(void) {
  init_fake_jni();
  td_TestJniNullMid();
  int ok = 1;
  if (g_get_static_method_id_calls != 1) {
    printf("FAIL: GetStaticMethodID calls=%d, want 1\n",
           g_get_static_method_id_calls);
    ok = 0;
  }
  if (g_call_static_void_calls != 0) {
    printf("FAIL: CallStaticVoidMethodA called %d times, want 0\n",
           g_call_static_void_calls);
    ok = 0;
  }
  if (g_exception_describe_calls != 1) {
    printf("FAIL: ExceptionDescribe calls=%d, want 1\n",
           g_exception_describe_calls);
    ok = 0;
  }
  if (g_exception_clear_calls != 1) {
    printf("FAIL: ExceptionClear calls=%d, want 1\n",
           g_exception_clear_calls);
    ok = 0;
  }
  if (g_code_call_exception_calls != 1) {
    printf("FAIL: td_log_code_call_exception calls=%d, want 1\n",
           g_code_call_exception_calls);
    ok = 0;
  }
  if (g_last_jni_error != 1) {
    printf("FAIL: last JNI error=%d, want 1\n", g_last_jni_error);
    ok = 0;
  }
  if (g_pending_exception != 0) {
    printf("FAIL: exception still pending\n");
    ok = 0;
  }
  if (ok) printf("D-INT-49 PASS: null mid handled without calling through\n");
  return ok ? 0 : 1;
}
