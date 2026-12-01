// Minimal app object for linker tests: defines the NativeActivity
// entry point and calls one runtime helper (td_print).
extern int td_print(const char* text);

int ANativeActivity_onCreate(void* activity, void* saved_state,
                             long saved_size) {
  (void)activity;
  (void)saved_state;
  (void)saved_size;
  return td_print("hello");
}
