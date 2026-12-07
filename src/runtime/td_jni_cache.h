// TieDirect stage-2 JNI cache slots (D-BE-12, S2-N33).
//
// Contract shared by the AArch64 backend (which emits the .bss slots)
// and the runtime (whose td_jni_init_cache() fills them at JNI_OnLoad).
//
// Each cache item is a PAIR of 8-byte .bss slots, following the naming
// in src/backend-aarch64/jni_calls.h (C-N39):
//   __td_jni_class_<id>   cached jclass (NewGlobalRef)
//   __td_jni_method_<id>  cached jmethodID / jfieldID
// A single 8-byte slot cannot hold a (class, method) pair, so the
// stage-2 design §1.2.3 shorthand "__td_jni_cache_<n>" is read as this
// pair, not as one slot (see stage2/w3-w4-NOTES.md).
//
// Slot id space:
//   0 .. TD_JNI_CACHE_COUNT-1 : the fixed framework table below. The
//     runtime fills these eagerly in td_jni_init_cache().
//   TD_JNI_CACHE_COUNT ..     : IR call_binding sites, numbered by the
//     binding id ("bind<N>:member" -> slot base TD_JNI_CACHE_COUNT+N).
//     Filled lazily by the JNI call sequence (jni_calls.h) when
//     CallBinding lowering lands; the runtime never touches them.
//
// The fixed framework table is the §3.3 JNI call list minus the
// package-dependent carrier-class entries: carrier classes
// (TieDirectActivity / TieDirectReceiver) and their mNativeHandle
// field are resolved lazily from the activity instance itself
// (GetObjectClass), because the runtime never learns the app package;
// see td_set_activity_handle() in td_runtime.c.
#ifndef TIEDIRECT_TD_JNI_CACHE_H
#define TIEDIRECT_TD_JNI_CACHE_H

#ifdef __cplusplus
extern "C" {
#endif

// Fixed framework cache items, in fill order (td_runtime.c owns the
// (class, method, descriptor) table indexed by these ids).
enum TdJniCacheSlot {
  TD_JNI_CACHE_REQUEST_PERMISSIONS = 0,  // Activity.requestPermissions
  TD_JNI_CACHE_CHECK_PERMISSION = 1,     // Context.checkSelfPermission
  TD_JNI_CACHE_SHOULD_SHOW_RATIONALE = 2,  // Activity.shouldShow...
  TD_JNI_CACHE_REGISTER_RECEIVER = 3,    // Context.registerReceiver
  TD_JNI_CACHE_INTENT_GET_ACTION = 4,    // Intent.getAction
  TD_JNI_CACHE_INTENT_GET_DATA = 5,      // Intent.getData
  TD_JNI_CACHE_URI_TO_STRING = 6,        // Uri.toString
  TD_JNI_CACHE_INTENT_FILTER_INIT = 7,   // IntentFilter.<init>
  // 第 3 段 W5：MotionEvent.getAction（悬浮窗触摸转发桩 td_on_overlay_touch
  // 读触摸动作 ACTION_DOWN/MOVE/UP 时用；W6 的事件分发再按动作值分发）。
  TD_JNI_CACHE_MOTION_EVENT_GET_ACTION = 8,  // MotionEvent.getAction
  // 第 3 段 W6：Activity.startActivityForResult（启动活动并等待返回）。
  TD_JNI_CACHE_START_ACTIVITY_FOR_RESULT = 9,  // Activity.startActivityForResult
  // D-75 H1：UI 恢复唤醒的 Handler（主 looper）。10/11 是实例方法
  // （GetMethodID）；12 是静态方法 getMainLooper（GetStaticMethodID
  // 填充——GetMethodID 在 ART 上决议不了静态方法，D-INT-46）。
  TD_JNI_CACHE_HANDLER_INIT = 10,  // Handler.<init>(Looper)
  TD_JNI_CACHE_HANDLER_POST = 11,  // Handler.post(Runnable)
  TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER = 12,  // Looper.getMainLooper
  TD_JNI_CACHE_COUNT = 13
};

#ifdef __cplusplus
}
#endif

#endif  // TIEDIRECT_TD_JNI_CACHE_H
