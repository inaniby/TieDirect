// Fixture for V-S10 (D-INT-58): references an undefined symbol td_,
// like the pre-fix webview/code-a .so whose vtable slot pointed at a
// bare "td_" with no native definition. The shared-library link must
// still succeed (shared libs tolerate undefined symbols); verify-apk
// V-S10 must reject the resulting .so, while the good .so passes.
extern void td_(void);

int ANativeActivity_onCreate(void* activity, void* saved_state,
                             long saved_size) {
  (void)activity;
  (void)saved_state;
  (void)saved_size;
  td_();
  return 0;
}
