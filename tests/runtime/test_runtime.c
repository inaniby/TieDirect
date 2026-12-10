// test_runtime.c -- runtime unit tests (stage 2, W3+W4).
//
// Compiles test_runtime.c + src/runtime/td_runtime.c with host gcc
// -std=c17 -Wall -Wextra -Werror and runs the binary. The runtime is
// tested against a fake JNI (JavaVM/JNIEnv tables at exactly the slot
// indices td_runtime.c reads — verified against the host JDK jni.h),
// and the fake JavaVM* is a pointer to the table pointer, exactly
// like the real ABI (NDK jni.h: typedef const struct JNIInvokeInterface*
// JavaVM) — passing the table itself hid the missing dereference
// until the 10th device log (D-INT-43). The fake JNIEnv* is the same
// shape (D-INT-44): a fake JNIEnvExt object whose first field is the
// table pointer — passing the table itself hid the missing
// dereference until the 11th device log (SIGSEGV in td_jni_init_cache,
// first FindClass blr jumping to heap).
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
//
// 第 4 阶段 E9：桥单测汇总（设计稿 §11.1；无新诊断码，见 S4-E7 (a)）。
// E3–E7 的 5 个桥单测全部注册进 main()（顺序 E3 → E4 → E5 → E6 → E7，
// 各函数首尾均复位任务/桥表/接收器，互不依赖）；下表是 §11.1 的九节
// 逐节落点（节后括号为函数内小节）：
//   登记         E3 §A（6 入口各登记、各查到；广播 filter 按内容比对，
//                  空/NULL 动作不匹配）+ §B（重复登记得两条独立条目）
//   表满         E3 §C（填满 32 条后新任务立即以通用码 1 失败、不 panic；
//                  打日志 "bridge table full"；直接登记返 0）
//   未注册动作   E3 §D（任务立即以通用码 1 失败、表里不留条目）；
//                  编译期对照见 tests/sema/test_sema.cpp E9：
//                  同形态源码在 sema 层编过，失败是运行期的
//   有无事件块   E4 §A（有事件块：事件块先跑、桥后完成、返回值原样、
//                  发火返回时等待者已同步恢复）
//                + §B（无事件块：桥照常完成、返回值 0）
//                + §C（无等待者分发零变化：不排空、恢复仍在队列里）
//   四种结果     E5 §A–D（按键 int64 位模式 / 触摸 x,y / 广播动作+意图
//                  同一份指针 / 网页文本指针位模式）+ E4 §G（触摸与
//                  网页结果经真实发火路径）
//   取消摘除     E6 §A（取消即终态摘除、再发火无完成、重订阅正常）
//                + §B（取消返回值）+ §C（取消后 `等待` 传播）
//                + E4 §E（恢复段内取消另一等待者，两段分离 R-E2）
//                + E4 §I（发火时跳过已终态任务，§6.1 懒性防线）
//   销毁失败     E6 §D（td_on_destroy 后等待者以通用码 1 失败）
//                + §E（裸调用不报错：订阅后无人等不是错误）
//   成对事件     E7 §A（加载失败 → 任务失败，错误码 -2 原样透传、
//                  信息 = 描述、条目摘除、后续成功不再完成）
//                + §B（成功路径回归锚点）+ §C（失败后重订阅）
//                + §D（其它事件无失败配对）+ §E（失败事件到达时
//                  事件块仍先跑）+ E4 §H（失败事件完成）
//   多等待者广播 E4 §F（同一事件两个等待者都完成，各得一份新结果
//                  对象）+ E3 §B（重复登记条目独立）
// E9 本身不在运行期加新测试函数：诊断负向在 sema 层（TD-F-304/518、
// TD-F-301、编译期对照），见 tests/sema/test_sema.cpp 的 E9 节。
#define _DEFAULT_SOURCE  // usleep (第 4 阶段 C6 的轮询等待用）
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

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
// The 26 backend-emitted JNI cache slot symbols (td_jni_cache.h):
// .bss pairs the backend emits for every module; the runtime fills
// them at JNI_OnLoad. Defined here because the test links no backend
// object. (13 fixed framework slots: 0-9 stage 2/3, 10-12 D-75 H1
// Handler/Looper.)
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
void* __td_jni_class_8 = NULL;  // 第 3 段 W5：MotionEvent.getAction
void* __td_jni_method_8 = NULL;
// 第 3 段 W6：Activity.startActivityForResult（启动活动并等待返回）。
void* __td_jni_class_9 = NULL;
void* __td_jni_method_9 = NULL;
// D-75 H1：Handler / Looper 缓存槽（10 Handler.<init>、11 Handler.post、
// 12 Looper.getMainLooper）。
void* __td_jni_class_10 = NULL;
void* __td_jni_method_10 = NULL;
void* __td_jni_class_11 = NULL;
void* __td_jni_method_11 = NULL;
void* __td_jni_class_12 = NULL;
void* __td_jni_method_12 = NULL;

// ---------------------------------------------------------------------------
// Fake JNI. The runtime indexes the JNIEnv* table directly
// (TD_JNI_FN), so this table must place each fake at the index
// td_runtime.c reads. Indices verified against the host JDK jni.h
// (struct JNINativeInterface_, counting reserved0..3 first):
// FindClass 6, ExceptionOccurred 15, ExceptionDescribe 16,
// ExceptionClear 17, NewGlobalRef 21, DeleteGlobalRef 22,
// DeleteLocalRef 23, IsSameObject 24 (B2-1), NewObject 28, GetObjectClass 31,
// GetMethodID 33, CallObjectMethod 34 (the varargs form — the runtime
// calls it with no varargs for the no-arg getData/toString methods,
// with two varargs for registerReceiver, and with three varargs for
// the API 34+ registerReceiver overload, D-INT-46), CallBoolean 37 (varargs
// form, one String vararg), CallIntMethod 49 (varargs form, one String
// vararg), CallVoidMethod 61 (varargs form, String[] + int), GetFieldID
// 94, SetLongField 110, GetStaticMethodID 113 (D-INT-46: resolves
// static methods only; GetMethodID 33 resolves instance methods
// only), CallStaticObjectMethod 114 (D-75 H1: Looper.getMainLooper,
// no-arg static call), NewStringUTF 167, GetStringUTFLength 168,
// GetStringUTFChars 169, ReleaseStringUTFChars 170, GetArrayLength
// 171, NewObjectArray 172, GetObjectArrayElement 173,
// SetObjectArrayElement 174, GetIntArrayElements 187,
// ReleaseIntArrayElements 195, RegisterNatives 215 (D-INT-45).
// JavaVM: AttachCurrentThread 4, GetEnv 6.
// ---------------------------------------------------------------------------
static void* g_env_table[216];
// Fake JNIEnvExt object (D-INT-44): the real ART JNIEnv* value is the
// address of the thread's JNIEnvExt object, whose first field is the
// JNINativeInterface* — so the runtime dereferences env once before
// indexing, exactly like the JavaVM* (see the file header). The fake
// env handed out is g_fake_jni_env_obj (== &g_fake_jni_env_obj[0]);
// [0] is the table pointer and [1..215] are NULL sentinels, so the
// old no-dereference indexing reads NULL instead of a callable
// pointer and fails loudly instead of jumping into the heap.
static void* g_fake_jni_env_obj[216];  // [0] = g_env_table
// The fake JavaVM function table (JNIInvokeInterface). The fake
// JavaVM* is &g_vm_obj, NOT g_vm_table: the real ABI is a pointer to
// the table pointer (NDK jni.h: typedef const struct JNIInvokeInterface*
// JavaVM), so the runtime dereferences once before indexing. D-INT-43:
// the old fake passed the table itself as the JavaVM*, which matched
// the old runtime's missing dereference — test and code shared the
// wrong model, and the 10th device log proved it (TID == PID, yet
// "no JNIEnv" on every path).
static void* g_vm_table[8];
static void* g_vm_obj;  // == g_vm_table; the fake JavaVM* is &g_vm_obj

static char g_fake_class_obj;
static char g_fake_perm_jstr;
static char g_fake_intent_obj;
static char g_fake_uri_obj;
static char g_fake_uri_str;
static char g_fake_action_jstr;
static char g_fake_ping_jstr;  // 第 3 段 W6：多动作分发测试用
static char g_fake_pong_jstr;
static char g_fake_dbg_log_jstr;  // S4-SF：nativeOnDebugLog 的诊断行
static char g_fake_pkg_jstr;  // 第 3 件：getPackageName 返回的包名字符串
static char g_fake_tts_id_jstr;  // 第 4 阶段 C10：话语编号测试用
static char g_fake_activity_obj;
static char g_fake_activity_obj2;  // D-INT-80: second instance's clazz
static char g_fake_activity_class;
static char g_fake_class_name_jstr;
static char g_fake_new_obj;
static char g_fake_perm_array;
static char g_fake_looper_obj;  // D-75 H1：Looper.getMainLooper() 的假返回值
static void* g_fake_loader_obj;
static char g_fake_receiver_class_obj;
static char g_fake_notification_manager_obj;  // 第 4 阶段 B1-1：通知
static char g_fake_notification_obj;  // 第 4 阶段 B1-1：build() 的返回值
// 第 3 段 W5：模板载体类与 JS 接口类的 fake 类对象（loadClass 按
// 后缀返回其中一个，注册断言借此区分各载体类）。
static char g_fake_webview_client_class_obj;
static char g_fake_webchrome_client_class_obj;
static char g_fake_tts_init_class_obj;
static char g_fake_tts_progress_class_obj;
static char g_fake_overlay_class_obj;
static char g_fake_js_class_obj;
static char g_fake_java_lang_class_obj;  // C7：java/lang/Class 的 fake 类对象

#define FAKE_CLASS_OBJ ((void*)&g_fake_class_obj)
#define FAKE_PERM_JSTR ((void*)&g_fake_perm_jstr)
#define FAKE_INTENT ((void*)&g_fake_intent_obj)
#define FAKE_URI ((void*)&g_fake_uri_obj)
#define FAKE_URI_STR ((void*)&g_fake_uri_str)
#define FAKE_ACTION_JSTR ((void*)&g_fake_action_jstr)
#define FAKE_PING_JSTR ((void*)&g_fake_ping_jstr)  // 第 3 段 W6
#define FAKE_PKG_JSTR ((void*)&g_fake_pkg_jstr)  // 第 3 件：包名字符串
#define FAKE_PONG_JSTR ((void*)&g_fake_pong_jstr)
#define FAKE_TTS_ID_JSTR ((void*)&g_fake_tts_id_jstr)  // 第 4 阶段 C10
#define FAKE_DBG_LOG_JSTR ((void*)&g_fake_dbg_log_jstr)  // S4-SF：诊断行
#define FAKE_ACTIVITY_OBJ ((void*)&g_fake_activity_obj)
#define FAKE_ACTIVITY_OBJ2 ((void*)&g_fake_activity_obj2)
#define FAKE_ACTIVITY_CLASS ((void*)&g_fake_activity_class)
#define FAKE_CLASS_NAME_JSTR ((void*)&g_fake_class_name_jstr)
#define FAKE_NEW_OBJ ((void*)&g_fake_new_obj)
#define FAKE_LOOPER ((void*)&g_fake_looper_obj)  // D-75 H1：假主 looper
#define FAKE_NOTIFICATION_MANAGER ((void*)&g_fake_notification_manager_obj)
#define FAKE_NOTIFICATION ((void*)&g_fake_notification_obj)
#define FAKE_PERM_ARRAY ((void*)&g_fake_perm_array)
#define FAKE_FIELD_ID ((void*)(uintptr_t)0x4001)
#define FAKE_LOADER ((void*)&g_fake_loader_obj)
#define FAKE_RECEIVER_CLASS ((void*)&g_fake_receiver_class_obj)
#define FAKE_WEBVIEW_CLIENT_CLASS ((void*)&g_fake_webview_client_class_obj)
#define FAKE_WEBCHROME_CLIENT_CLASS ((void*)&g_fake_webchrome_client_class_obj)
#define FAKE_TTS_INIT_CLASS ((void*)&g_fake_tts_init_class_obj)
#define FAKE_TTS_PROGRESS_CLASS ((void*)&g_fake_tts_progress_class_obj)
#define FAKE_OVERLAY_CLASS ((void*)&g_fake_overlay_class_obj)
#define FAKE_JS_CLASS ((void*)&g_fake_js_class_obj)
#define FAKE_JAVA_LANG_CLASS ((void*)&g_fake_java_lang_class_obj)

// C7：ART 语义——java/lang/Class 的方法 getName 只在 Class 类对象上可
// 决议；在其它类对象上查即 NoSuchMethodError，在非 Class 对象上调即错。
// 旧 fake 对任意名字、任意类都返回 id（且 CallObjectMethod 不分对象一
// 律返回类名），掩盖了 td_jni_exception_code 在异常类自身上查 getName、
// 又在异常对象自身上调用的 bug（D-INT-91 附带发现）。
static int fake_is_class_object(void* obj) {
  return obj == FAKE_ACTIVITY_CLASS || obj == FAKE_RECEIVER_CLASS ||
         obj == FAKE_WEBVIEW_CLIENT_CLASS ||
         obj == FAKE_WEBCHROME_CLIENT_CLASS || obj == FAKE_TTS_INIT_CLASS ||
         obj == FAKE_TTS_PROGRESS_CLASS || obj == FAKE_OVERLAY_CLASS ||
         obj == FAKE_JS_CLASS;
}

static const char* g_find_class_names[16];
static char g_find_class_name_bufs[16][128];
static void* g_find_class_rets[16];
static int g_find_class_count;
static const char* g_get_method_names[16];
static const char* g_get_method_sigs[16];
static void* g_get_method_rets[16];
static void* g_get_method_clazzes[16];  // C7：GetMethodID 的 clazz 参数记录
static int g_get_method_count;
static void* g_getname_mid;  // method id of Class.getName, if resolved
// D-INT-66: module string table for the carrier-field helpers
// (td_activity_field_get/set take the field name + JNI descriptor by
// table id). Defined here (strong) so the runtime's weak extern
// resolves to it. No other test reads the table (nothing calls
// td_string_from_utf8), so this is inert for them. Ids: 0 计数, 1 I,
// 2 意图对象, 3 Landroid/content/Intent;, 4 标题,
// 5 Ljava/lang/String;.
static const char kDint66NameCount[] = "计数";
static const char kDint66SigInt[] = "I";
static const char kDint66NameIntent[] = "意图对象";
static const char kDint66SigIntent[] = "Landroid/content/Intent;";
static const char kDint66NameTitle[] = "标题";
static const char kDint66SigString[] = "Ljava/lang/String;";
const TdStringEntry __td_string_table[] = {
    {kDint66NameCount, (int64_t)sizeof(kDint66NameCount) - 1},
    {kDint66SigInt, (int64_t)sizeof(kDint66SigInt) - 1},
    {kDint66NameIntent, (int64_t)sizeof(kDint66NameIntent) - 1},
    {kDint66SigIntent, (int64_t)sizeof(kDint66SigIntent) - 1},
    {kDint66NameTitle, (int64_t)sizeof(kDint66NameTitle) - 1},
    {kDint66SigString, (int64_t)sizeof(kDint66SigString) - 1},
};
const int64_t __td_string_table_count =
    (int64_t)(sizeof(__td_string_table) / sizeof(__td_string_table[0]));

// 第 3 段 W6：方法 id 记录（与 g_getname_mid 同款，供转发器/接收器
// 断言用）：MotionEvent.getX/getY（float 读数）、JsResult.confirm
// （脚本弹窗接受）、IntentFilter.addAction（多动作重建）、
// WebView.getUrl（进度事件的懒解析）。
static void* g_getx_mid;
static void* g_gety_mid;
static void* g_confirm_mid;
static void* g_addaction_mid;
static void* g_geturl_mid;
// 第 3 件：发送广播的方法 id 记录（与 g_geturl_mid 同款）：
// Context.getPackageName（包名）、Intent.setPackage（限定包名）、
// Context.sendBroadcast（发出）、Intent.<init>(String)（构造）。
static void* g_getpackagename_mid;
static void* g_set_package_mid;
static void* g_send_broadcast_mid;
static void* g_intent_ctor_mid;
// D-INT-80: KeyEvent.getAction/getKeyCode mids. fake_call_int_method
// dispatches on them (like getX/getY for floats): getAction returns
// g_call_int_ret, getKeyCode returns g_key_code_ret, so a key test
// can set action and code independently.
static void* g_getaction_mid;
static void* g_getkeycode_mid;
static int32_t g_key_code_ret = -1;
static float g_float_x;
static float g_float_y;
// Stage-3 W2: the exception class name the fake reports for
// Class.getName (NULL = default "com.example.demo.TieDirectActivity").
// Lets td_jni_exception_code tests drive mapped/unmapped lookups.
static const char* g_fake_class_name_override;
static const char* g_fake_tts_id_override;  // 第 4 阶段 C10：话语编号
// D-INT-47: unregisterReceiver probe recording (same pattern as
// g_getname_mid): the destroy hook resolves it lazily, and the test
// asserts the exact method id + signature the hook called with.
static void* g_unregister_mid;
static const char* g_unregister_sig;
// D-INT-80: Activity.finish probe recording (same pattern):
// td_activity_finish resolves it lazily on the Activity path.
static void* g_finish_mid;
static const char* g_finish_sig;
static void* g_last_global_ref_input;
static int g_exception_pending;
static int g_exception_clear_count;
static int g_exception_describe_count;
// D-INT-42: device-loader model. When set, FindClass fails for app
// classes (anything not under android/ or java/) with a pending
// exception, exactly like the boot loader on device (D-INT-28); the
// only way to resolve an app class is the activity's ClassLoader.
static int g_find_class_fail_app_classes;
static void* g_getclassloader_mid;
static void* g_loadclass_mid;
static int g_loadclass_count;
static char g_loadclass_name[128];
// 第 3 段 W5：loadClass 名称历史（setup_fake_jni 时清零；单次
// g_loadclass_name 只留最后一次调用，注册断言须核对 6 个载体类
// 逐个都被加载过，故另记历史）。
static char g_loadclass_history[16][128];
static int g_loadclass_history_count;
// D-INT-45: loadClass failure control. When set, the fake loader
// returns NULL with a pending exception, modelling a DEX with no
// receiver class (a carrier-less app).
static int g_loadclass_fail;
// D-INT-45: RegisterNatives recording. The fake records every
// registered method (clazz, name, signature, function pointer); the
// return code is controllable, so the tests can assert the exact
// registration table and model ART's by-name lookup on device.
typedef struct {
  const char* name;
  const char* signature;
  void* fn_ptr;
} FakeJNINativeMethod;  // same layout as JNINativeMethod / TdJNINativeMethod
#define MAX_REG_NATIVES 64  // 第 3 段 W5：14 载体 + JS 接口方法须同表共存；
// S4-DBG：29 载体 + 2 JS = 31，direct/partial 调用再 +3；
// 32 已不够（(2) 占 31 后 (8) 再 +14 即溢，见 3620 行）
static void* g_reg_native_clazz[MAX_REG_NATIVES];
static char g_reg_native_names[MAX_REG_NATIVES][64];
static char g_reg_native_sigs[MAX_REG_NATIVES][128];
static void* g_reg_native_fns[MAX_REG_NATIVES];
static int g_register_natives_count;
static int32_t g_register_natives_ret;  // 0 = success (JNI_OK)
// D-INT-45: declaration-probe control. GetMethodID returns NULL with a
// pending exception for these names, modelling a class that does not
// declare the method (a plain NativeActivity app has no DEX carrier).
// D-INT-46: the same list gates fake_get_static_method_id -- a
// carrier-less app declares none of the three static natives either.
// D-INT-80: sized 32 (was 16): the null list now holds all 21
// natives + 2 JS methods (S4-DBG: 20 -> 27，+7 缎带 native；
// S4-SF：27 -> 21，− 7 旧 debug native + 1 nativeOnDebugLog；
// 23 <= 32，容量不动）。
static const char* g_get_method_id_null_names[32];
static int g_get_method_id_null_count;
// D-INT-46: ART's static/instance split, modelled. The carrier native
// methods are static (DEX access_flags 0x109); GetMethodID resolves
// instance methods only and GetStaticMethodID static methods only.
// The D-INT-45 fake returned ids from GetMethodID for any name, which
// hid the probe bug for a full round (13th/14th device logs: all
// three "not declared, skipped" although the DEX declares them).
typedef struct {
  void* clazz;
  const char* name;
  const char* sig;
} FakeStaticMethod;
static const FakeStaticMethod kFakeStaticMethods[] = {
    {FAKE_ACTIVITY_CLASS, "nativeOnPermissionResult",
     "(JI[Ljava/lang/String;[I)V"},
    {FAKE_ACTIVITY_CLASS, "nativeOnActivityResult",
     "(JIILandroid/content/Intent;)V"},
    // 第 4 阶段 C13：任务事件通用转发（Activity 份；TTS 双监听器份
    // 见下，与各自的 nativeOnTts* 条目相邻）。
    {FAKE_ACTIVITY_CLASS, "nativeOnTaskEvent", "(JIJ)V"},
    // D-75 H4：UI 恢复唤醒 tick（Activity 份；DEX 侧只在 Activity
    // 载体上声明，注册探针与 nativeOnTaskEvent 同款）。
    {FAKE_ACTIVITY_CLASS, "nativeOnUiResume", "()V"},
    // S4-SF：只剩 1 个 debug native（nativeOnDebugLog）+ dispatch
    // 探针（设计稿 §4.2；两载体共用，探针与 nativeOnTaskEvent 同款，
    // miss 即 info 级跳过——fake 表里须有，否则探针 miss 会多打
    // describe，见 3017 行附近的断言）。
    {FAKE_ACTIVITY_CLASS, "nativeOnDebugLog", "(Ljava/lang/String;)V"},
    {FAKE_ACTIVITY_CLASS, "nativeOnDebugDispatchProbe",
     "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V"},
    {FAKE_RECEIVER_CLASS, "nativeOnBroadcast", "(JLjava/lang/String;Landroid/content/Intent;)V"},
    // 第 3 段 W5：模板 5 类的 11 个 native 方法（设计 §4.2，签名与
    // carrier_templates.cpp 的 kTemplateClasses 逐行一致）。
    {FAKE_WEBVIEW_CLIENT_CLASS, "nativeOnPageFinished",
     "(JLandroid/webkit/WebView;Ljava/lang/String;)V"},
    {FAKE_WEBVIEW_CLIENT_CLASS, "nativeOnReceivedError",
     "(JLandroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V"},
    {FAKE_WEBVIEW_CLIENT_CLASS, "nativeShouldOverrideUrlLoading",
     "(JLandroid/webkit/WebView;Ljava/lang/String;)Z"},
    {FAKE_WEBCHROME_CLIENT_CLASS, "nativeOnProgressChanged",
     "(JLandroid/webkit/WebView;I)V"},
    {FAKE_WEBCHROME_CLIENT_CLASS, "nativeOnJsAlert",
     "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
     "Landroid/webkit/JsResult;)Z"},
    {FAKE_WEBCHROME_CLIENT_CLASS, "nativeOnJsConfirm",
     "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
     "Landroid/webkit/JsResult;)Z"},
    {FAKE_TTS_INIT_CLASS, "nativeOnTtsInit", "(JI)V"},
    {FAKE_TTS_INIT_CLASS, "nativeOnTaskEvent", "(JIJ)V"},
    {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsStart",
     "(JLjava/lang/String;)V"},
    {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsDone", "(JLjava/lang/String;)V"},
    {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsError",
     "(JLjava/lang/String;)V"},
    // D-INT-104：话语被停止（onStop；与 kTtsProgressListenerMethods 同表）。
    {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsStop",
     "(JLjava/lang/String;Z)V"},
    {FAKE_TTS_PROGRESS_CLASS, "nativeOnTaskEvent", "(JIJ)V"},
    {FAKE_OVERLAY_CLASS, "nativeOnOverlayTouch",
     "(JLandroid/view/View;Landroid/view/MotionEvent;)Z"},
    // D-INT-80: the Activity-carrier destroy + input natives
    // (signatures match td_runtime.c kActivityNatives).
    {FAKE_ACTIVITY_CLASS, "nativeOnDestroy", "(Landroid/app/Activity;)V"},
    {FAKE_ACTIVITY_CLASS, "nativeOnTouchEvent",
     "(JLandroid/view/MotionEvent;)Z"},
    {FAKE_ACTIVITY_CLASS, "nativeOnKeyEvent", "(JLandroid/view/KeyEvent;)Z"},
    // 第 3 段 W5：JS 接口类测试用的两个 nativeJs_* 方法（设计 §4.3）。
    {FAKE_JS_CLASS, "nativeJs_greet",
     "(JLjava/lang/String;)Ljava/lang/String;"},
    {FAKE_JS_CLASS, "nativeJs_add", "(JII)I"},
};
// S4-DBG：16 槽正好被 1 getMainLooper + 14 activity + 1 receiver
// 占满（模板探针已记不下）；扩到 64，留足余量。
static const char* g_get_static_method_names[64];
static const char* g_get_static_method_sigs[64];
static void* g_get_static_method_clazzes[64];
static void* g_get_static_method_rets[64];
static int g_get_static_method_count;
// D-INT-46: registerReceiver overload model (API 34+). The 3-arg
// overload (BroadcastReceiver, IntentFilter, int) exists only on API
// 34+; when g_register_receiver_3arg_missing is set, GetMethodID
// returns NULL for it, modelling an older device. The 2-arg overload
// throws SecurityException for a non-system broadcast on API 34+;
// when g_register_receiver_2arg_throws is set, the fake models that
// (the 13th/14th device logs' "broadcast registerReceiver failed").
static int g_register_receiver_3arg_missing;
static int g_register_receiver_2arg_throws;
static void* g_reg_recv_2arg_mid;  // method id of the 2-arg overload
static void* g_reg_recv_3arg_mid;  // method id of the 3-arg overload
static int g_reg_recv_2arg_used;
static int g_reg_recv_3arg_used;
static int32_t g_reg_recv_flags;  // flags arg of the 3-arg call
static int32_t g_call_object_arg2;  // third vararg of CallObjectMethod
static int g_delete_local_ref_count;
// D-INT-47: DeleteGlobalRef recording for the destroy hook (slot 22).
static int g_delete_global_ref_count;
static void* g_delete_global_ref_obj;
static int g_call_object_count;
static void* g_call_object_method;
static void* g_call_object_arg0;
static void* g_call_object_arg1;
static int g_call_boolean_count;
static unsigned char g_call_boolean_ret = 1;
static void* g_call_boolean_arg;
static int32_t g_grant_elems[1] = {0};
static int g_release_int_array_count;
static int32_t g_release_int_array_mode = -1;
static int g_get_env_count;
static int g_attach_count;
// D-INT-43: controllable GetEnv/Attach outcomes for the attach-path
// tests (0 = JNI_OK; -2 = JNI_EDETACHED for GetEnv, failure for
// AttachCurrentThread), plus the recorded attach arguments and the
// DetachCurrentThread call count.
static int32_t g_get_env_ret = 0;
static int32_t g_attach_ret = 0;
// 第 4 阶段 C6：非主线程的 GetEnv 也报 JNI_EDETACHED（工作池/独立
// 线程首次调 JNI 时走 attach）。置 1 时才生效；主线程的 GetEnv 恒
// 成功（g_main_tid 在 setup_fake_jni 里记录，即调用它的主线程）。
static int g_get_env_detach_nonmain = 0;
static pthread_t g_main_tid;
static void* g_attach_args = NULL;
static int32_t g_attach_args_version = 0;
static const char* g_attach_args_name = NULL;
static int g_jni_detach_count;
static void* g_set_long_field_obj;
static void* g_set_long_field_id;
static int64_t g_set_long_field_value;
static int g_set_long_field_count;
static void* g_get_object_class_arg;
static const char* g_get_field_name;
static const char* g_get_field_sig;
// W5/W6 builtins.
static int g_call_int_count;
static int32_t g_call_int_ret = -1;
static void* g_call_int_obj;
static void* g_call_int_method;
static void* g_call_int_arg;
static int g_call_void_count;
static void* g_call_void_obj;
static void* g_call_void_method;
static void* g_call_void_arg0;
static int32_t g_call_void_arg1;
static int g_raise_exception_in_call_void;
static int g_raise_exception_in_call_int;  // 第 4 阶段 C10：同款，
// 供 td_tts_speak_task 的 speak 抛异常场景（speak 是 CallIntMethod）。
static int g_new_string_utf_count;
static char g_new_string_utf_arg[256];
static int g_new_object_count;
static void* g_new_object_clazz;
static void* g_new_object_method;
static void* g_new_object_arg;
static void* g_new_object_clazzes[4];
static void* g_new_object_methods[4];
// D-75 H1：NewObject 失败注入（置 1 时 fake_new_object 返 NULL，
// 模拟 Handler 构造失败的降级路径；用后须清零）。
static int g_new_object_fail;
// D-75 H1：CallStaticObjectMethod（Looper.getMainLooper）的调用记录
// 与失败注入（置 1 时返 NULL + 挂起异常，模拟取主 looper 失败）。
static int g_call_static_object_count;
static void* g_call_static_object_clazz;
static void* g_call_static_object_method;
static int g_call_static_object_fail;
static void* g_getmainlooper_mid;  // Looper.getMainLooper 的方法 id
static int g_new_object_array_count;
// 第 4 阶段 B1-1：通知任务形态的 fake 探针（方法 id 由
// fake_get_method_id 按名 + 签名记录，与 g_getx_mid 同款）。
static void* g_get_system_service_mid;  // Context.getSystemService
static void* g_create_channel_mid;  // NotificationManager.createNotificationChannel
static void* g_channel_ctor_mid;  // NotificationChannel.<init>(String, CharSequence, int)
static void* g_builder_ctor_mid;  // Notification$Builder.<init>(Context, String)
static void* g_set_title_mid;  // Builder.setContentTitle
static void* g_set_text_mid;  // Builder.setContentText
static void* g_set_icon_mid;  // Builder.setSmallIcon
static void* g_build_mid;  // Builder.build
static void* g_notify_mid;  // NotificationManager.notify
static int g_create_channel_count;
static int g_create_channel_fail;  // 置 1 时 createNotificationChannel 抛异常（-2 场景）
static void* g_create_channel_obj;
static int g_notify_called;
static int32_t g_notify_id;  // notify 的首参（固定 1）
static int g_notify_throws;  // 置 1 时 notify 抛异常（通用码 1 场景）
static int32_t g_set_icon_id;  // setSmallIcon 的首参（框架 drawable id）
static int g_channel_ctor_called;
static void* g_channel_ctor_arg0;  // 渠道 id 串
static void* g_channel_ctor_arg1;  // 渠道名串
static int32_t g_channel_ctor_arg2;  // 重要度（IMPORTANCE_DEFAULT = 3）
static int g_builder_ctor_called;
static void* g_builder_ctor_arg0;  // 活动对象
// 第 4 阶段 B1-1：静态字段读 fake（JNI 槽 144 GetStaticFieldID、
// 150 GetStaticIntField；SDK_INT 与 ic_dialog_info 各一字段 id）。
static const char* g_get_static_field_names[16];
static const char* g_get_static_field_sigs[16];
static void* g_get_static_field_rets[16];
static int g_get_static_field_count;
static int g_get_static_field_fail;  // 置 1 时字段查找失败（返 NULL + 挂起异常）
static void* g_sdk_int_field_id;  // Build.VERSION.SDK_INT 的字段 id
static void* g_icon_field_id;  // android.R$drawable.ic_dialog_info 的字段 id
static int32_t g_fake_sdk_int = 34;  // fake 的 Build.VERSION.SDK_INT
static int32_t g_fake_icon_id = 17301543;  // fake 的 ic_dialog_info
static int g_get_static_int_field_count;
static void* g_new_object_arg1;  // fake_new_object 的第 2 个变参
static int32_t g_new_object_arg2;  // fake_new_object 的第 3 个变参（int）
static int32_t g_new_object_array_len;
static void* g_new_object_array_elem_class;
static int g_set_object_array_count;
static void* g_set_object_array_array;
static int32_t g_set_object_array_index;
static void* g_set_object_array_value;

static const char* fake_string_for(void* jstr) {
  if (jstr == FAKE_PERM_JSTR) return "android.permission.CAMERA";
  if (jstr == FAKE_URI_STR) return "content://x/y";
  if (jstr == FAKE_ACTION_JSTR) return "android.intent.action.BOOT_COMPLETED";
  // 第 3 段 W6：多动作分发的两个测试动作。
  if (jstr == FAKE_PING_JSTR) return "com.example.demo.PING";
  if (jstr == FAKE_PONG_JSTR) return "com.example.demo.PONG";
  // 第 4 阶段 C10：话语编号由测试设定（默认 ""，即非任务编号）。
  if (jstr == FAKE_TTS_ID_JSTR) {
    if (g_fake_tts_id_override != NULL) return g_fake_tts_id_override;
    return "";
  }
  if (jstr == FAKE_CLASS_NAME_JSTR) {
    if (g_fake_class_name_override != NULL)
      return g_fake_class_name_override;
    return "com.example.demo.TieDirectActivity";
  }
  // S4-SF：nativeOnDebugLog 的诊断行（5 行格式串之一的实例化）。
  if (jstr == FAKE_DBG_LOG_JSTR) return "dbg fps=60 frame_max=16 ms";
  return "";
}

static void* fake_find_class(void* env, const char* name) {
  (void)env;
  // D-INT-42 device-loader model: FindClass from native code resolves
  // via the boot loader and cannot see app DEX classes (D-INT-28).
  // Framework classes resolve; app classes fail with a pending
  // exception, exactly as on the device.
  if (g_find_class_fail_app_classes && name != NULL &&
      strncmp(name, "android/", 8) != 0 &&
      strncmp(name, "java/", 5) != 0) {
    if (g_find_class_count < 16) {
      size_t n = strlen(name);
      if (n >= sizeof(g_find_class_name_bufs[0]))
        n = sizeof(g_find_class_name_bufs[0]) - 1;
      memcpy(g_find_class_name_bufs[g_find_class_count], name, n);
      g_find_class_name_bufs[g_find_class_count][n] = '\0';
      g_find_class_names[g_find_class_count] =
          g_find_class_name_bufs[g_find_class_count];
      g_find_class_rets[g_find_class_count] = NULL;
    }
    ++g_find_class_count;
    g_exception_pending = 1;
    return NULL;
  }
  void* r = (void*)(uintptr_t)(0x1000 + g_find_class_count);
  if (g_find_class_count < 16) {
    // Copy: the caller may pass a heap buffer it frees right after
    // the call (the receiver binary name in td_register_receiver).
    size_t n = name != NULL ? strlen(name) : 0;
    if (n >= sizeof(g_find_class_name_bufs[0]))
      n = sizeof(g_find_class_name_bufs[0]) - 1;
    if (name != NULL) memcpy(g_find_class_name_bufs[g_find_class_count],
                             name, n);
    g_find_class_name_bufs[g_find_class_count][n] = '\0';
    g_find_class_names[g_find_class_count] =
        g_find_class_name_bufs[g_find_class_count];
    g_find_class_rets[g_find_class_count] = r;
  }
  ++g_find_class_count;
  return r;
}

static void* fake_new_global_ref(void* env, void* obj) {
  (void)env;
  g_last_global_ref_input = obj;
  return (void*)((uintptr_t)obj + 0x1000);
}

// B2-1 (S4-B2-1 (a)): fake IsSameObject (slot 24). ART semantics: a
// local ref and a global ref to one object are different pointers, so
// identity is judged by object, not pointer. The fake models a global
// ref as input + 0x1000 (fake_new_global_ref), so two refs are the
// same object when they are equal or one is the other's +0x1000 form;
// NULL equals NULL (JNI spec).
static unsigned char fake_is_same_object(void* env, void* obj1,
                                         void* obj2) {
  (void)env;
  if (obj1 == NULL || obj2 == NULL) return obj1 == obj2 ? 1 : 0;
  if (obj1 == obj2) return 1;
  uintptr_t a = (uintptr_t)obj1, b = (uintptr_t)obj2;
  if (a == b + 0x1000 || b == a + 0x1000) return 1;
  return 0;
}

static void* fake_get_method_id(void* env, void* clazz, const char* name,
                                const char* sig) {
  (void)env;
  (void)clazz;
  // D-INT-45: declaration probe. The runtime uses GetMethodID to test
  // whether the carrier declares a native method; a blocked name
  // returns NULL with a pending exception, like NoSuchMethodError on
  // device. Blocked probes are still recorded (with a NULL return) so
  // the tests can assert the probe happened.
  int blocked = 0;
  for (int i = 0; i < g_get_method_id_null_count; ++i) {
    if (strcmp(name, g_get_method_id_null_names[i]) == 0) {
      blocked = 1;
      break;
    }
  }
  // D-INT-46: the 3-arg registerReceiver overload exists only on API
  // 34+; when missing, the lookup fails, modelling an older device.
  if (!blocked && g_register_receiver_3arg_missing &&
      strcmp(name, "registerReceiver") == 0 &&
      strcmp(sig,
             "(Landroid/content/BroadcastReceiver;Landroid/content/"
             "IntentFilter;I)Landroid/content/Intent;") == 0) {
    blocked = 1;
  }
  // D-INT-46: GetMethodID resolves instance methods only. A static
  // method (the three carrier natives) returns NULL with a pending
  // exception, exactly like NoSuchMethodError on device -- the old
  // probe's failure, which this fake used to hide by returning an id
  // for any name.
  if (!blocked) {
    for (size_t i = 0;
         i < sizeof(kFakeStaticMethods) / sizeof(kFakeStaticMethods[0]);
         ++i) {
      if (strcmp(name, kFakeStaticMethods[i].name) == 0 &&
          strcmp(sig, kFakeStaticMethods[i].sig) == 0) {
        blocked = 1;
        break;
      }
    }
  }
  // D-75 H1: getMainLooper 是静态方法（D-INT-46）——GetMethodID
  // 在 ART 上决议不了静态方法，须返 NULL + 挂起异常；缓存填充走
  // GetStaticMethodID（见 fake_get_static_method_id 的同名分支）。
  // 旧 fake 对任意名字都返 id，会把“误用 GetMethodID 取静态方法”
  // 的 bug 藏起来（D-INT-46 的教训）。
  if (!blocked && strcmp(name, "getMainLooper") == 0) {
    blocked = 1;
  }
  // C7: getName 是 java/lang/Class 的方法，只在 Class 类对象上可决议；
  // 其它类上查即 NoSuchMethodError（ART 语义）。getClassLoader 不收紧：
  // 它也是 Context 的方法，Activity 类经继承可决议（加载 DEX 类的
  // 路径就靠它），fake 没有继承表，沿用旧的宽松模型。
  if (!blocked && strcmp(name, "getName") == 0 &&
      clazz != FAKE_JAVA_LANG_CLASS) {
    blocked = 1;
  }
  void* r;
  if (blocked) {
    r = NULL;
    g_exception_pending = 1;
  } else {
    r = (void*)(uintptr_t)(0x3000 + g_get_method_count);
  }
  if (g_get_method_count < 16) {
    g_get_method_names[g_get_method_count] = name;
    g_get_method_sigs[g_get_method_count] = sig;
    g_get_method_rets[g_get_method_count] = r;
    g_get_method_clazzes[g_get_method_count] = clazz;
  }
  if (!blocked) {
    if (strcmp(name, "getName") == 0) g_getname_mid = r;
    // D-75 H1：缓存表里有两个 <init>（IntentFilter 槽 7 与 Handler
    // 槽 10），只按签名记录 IntentFilter 的那一个——否则 Handler
    // 的 <init> 会把 g_intent_ctor_mid 覆盖掉（test_permission_builtins
    // 的 NewObject 断言用它认 IntentFilter 构造）。
    if (strcmp(name, "<init>") == 0 &&
        strcmp(sig, "(Ljava/lang/String;)V") == 0)
      g_intent_ctor_mid = r;
    // 第 3 段 W6：记录转发器/接收器断言用的方法 id。
    if (strcmp(name, "getX") == 0) g_getx_mid = r;
    if (strcmp(name, "getY") == 0) g_gety_mid = r;
    if (strcmp(name, "getAction") == 0) g_getaction_mid = r;  // D-INT-80
    if (strcmp(name, "getKeyCode") == 0) g_getkeycode_mid = r;  // D-INT-80
    if (strcmp(name, "confirm") == 0) g_confirm_mid = r;
    if (strcmp(name, "addAction") == 0) g_addaction_mid = r;
    if (strcmp(name, "getUrl") == 0) g_geturl_mid = r;
    // 第 3 件：发送广播的方法 id 记录。
    if (strcmp(name, "getPackageName") == 0) g_getpackagename_mid = r;
    if (strcmp(name, "setPackage") == 0) g_set_package_mid = r;
    if (strcmp(name, "sendBroadcast") == 0) g_send_broadcast_mid = r;
    if (strcmp(name, "unregisterReceiver") == 0) {  // D-INT-47
      g_unregister_mid = r;
      g_unregister_sig = sig;
    }
    if (strcmp(name, "finish") == 0) {  // D-INT-80
      g_finish_mid = r;
      g_finish_sig = sig;
    }
    if (strcmp(name, "getClassLoader") == 0) g_getclassloader_mid = r;
    if (strcmp(name, "loadClass") == 0) g_loadclass_mid = r;
    // 第 4 阶段 B1-1：通知任务形态的方法 id 记录（与 g_geturl_mid
    // 同款；<init> 按签名区分渠道构造与 Builder 构造）。
    if (strcmp(name, "getSystemService") == 0)
      g_get_system_service_mid = r;
    if (strcmp(name, "createNotificationChannel") == 0)
      g_create_channel_mid = r;
    if (strcmp(name, "setContentTitle") == 0) g_set_title_mid = r;
    if (strcmp(name, "setContentText") == 0) g_set_text_mid = r;
    if (strcmp(name, "setSmallIcon") == 0) g_set_icon_mid = r;
    if (strcmp(name, "build") == 0) g_build_mid = r;
    if (strcmp(name, "notify") == 0) g_notify_mid = r;
    if (strcmp(name, "<init>") == 0) {
      if (strcmp(sig, "(Ljava/lang/String;Ljava/lang/CharSequence;I)V") ==
          0)
        g_channel_ctor_mid = r;
      else if (strcmp(sig, "(Landroid/content/Context;Ljava/lang/String;)V") ==
               0)
        g_builder_ctor_mid = r;
    }
    // D-INT-46: remember the registerReceiver overloads so the call
    // fake can tell the 2-arg and 3-arg calls apart.
    if (strcmp(name, "registerReceiver") == 0) {
      if (strcmp(sig,
                 "(Landroid/content/BroadcastReceiver;Landroid/content/"
                 "IntentFilter;)Landroid/content/Intent;") == 0)
        g_reg_recv_2arg_mid = r;
      else if (strcmp(sig,
                      "(Landroid/content/BroadcastReceiver;Landroid/content/"
                      "IntentFilter;I)Landroid/content/Intent;") == 0)
        g_reg_recv_3arg_mid = r;
    }
  }
  ++g_get_method_count;
  return r;
}

// D-INT-46: GetStaticMethodID (slot 113) resolves static methods
// only. Returns a method id only for a (class, name, signature) the
// fake declares static (the three carrier natives); anything else --
// an instance method, or a static method probed on the wrong class --
// returns NULL with a pending exception, exactly like ART. Blocked
// names (the null list) model a carrier-less app, as in
// fake_get_method_id.
static void* fake_get_static_method_id(void* env, void* clazz,
                                       const char* name, const char* sig) {
  (void)env;
  int blocked = 0;
  for (int i = 0; i < g_get_method_id_null_count; ++i) {
    if (strcmp(name, g_get_method_id_null_names[i]) == 0) {
      blocked = 1;
      break;
    }
  }
  void* r = NULL;
  if (!blocked) {
    for (size_t i = 0;
         i < sizeof(kFakeStaticMethods) / sizeof(kFakeStaticMethods[0]);
         ++i) {
      if (clazz == kFakeStaticMethods[i].clazz &&
          strcmp(name, kFakeStaticMethods[i].name) == 0 &&
          strcmp(sig, kFakeStaticMethods[i].sig) == 0) {
        r = (void*)(uintptr_t)(0x5000 + g_get_static_method_count);
        break;
      }
    }
    // D-75 H1: Looper.getMainLooper() 是静态方法，缓存填充经此取
    // id。按名决议（不限类对象）：fake 的 Looper 类对象是 FindClass
    // 造的合成指针（0x1000 + 计数），无类层级表可比对——与
    // getClassLoader 的宽松模型同例（见 fake_get_method_id 的
    // 注释）。方法 id 另记 g_getmainlooper_mid 供 H1 断言用。
    if (r == NULL && strcmp(name, "getMainLooper") == 0 &&
        strcmp(sig, "()Landroid/os/Looper;") == 0) {
      r = (void*)(uintptr_t)(0x5000 + g_get_static_method_count);
      g_getmainlooper_mid = r;
    }
  }
  if (r == NULL) g_exception_pending = 1;
  if (g_get_static_method_count < 64) {
    g_get_static_method_clazzes[g_get_static_method_count] = clazz;
    g_get_static_method_names[g_get_static_method_count] = name;
    g_get_static_method_sigs[g_get_static_method_count] = sig;
    g_get_static_method_rets[g_get_static_method_count] = r;
  }
  ++g_get_static_method_count;
  return r;
}

// 第 4 阶段 B1-1：GetStaticFieldID（JNI 槽 144）——读
// Build.VERSION.SDK_INT 与 android.R$drawable.ic_dialog_info 用。
// 每个字段名得一个 distinct 的字段 id（0x6000 + 计数），调用方按
// 字段 id 分发取值（见 fake_get_static_int_field）；失败注入时返
// NULL + 挂起异常（ART 语义：字段不存在即 NoSuchFieldError）。
static void* fake_get_static_field_id(void* env, void* clazz,
                                      const char* name, const char* sig) {
  (void)env;
  (void)clazz;
  void* r = (void*)(uintptr_t)(0x6000 + g_get_static_field_count);
  if (g_get_static_field_fail) {
    r = NULL;
    g_exception_pending = 1;
  }
  if (g_get_static_field_count < 16) {
    g_get_static_field_names[g_get_static_field_count] = name;
    g_get_static_field_sigs[g_get_static_field_count] = sig;
    g_get_static_field_rets[g_get_static_field_count] = r;
  }
  if (r != NULL) {
    if (strcmp(name, "SDK_INT") == 0) g_sdk_int_field_id = r;
    if (strcmp(name, "ic_dialog_info") == 0) g_icon_field_id = r;
  }
  ++g_get_static_field_count;
  return r;
}

// 第 4 阶段 B1-1：GetStaticIntField（JNI 槽 150）——按字段 id 返回
// fake 的 SDK_INT / 图标 id；未知字段返 0（运行时只查上述两字段）。
static int32_t fake_get_static_int_field(void* env, void* clazz,
                                         void* field) {
  (void)env;
  (void)clazz;
  ++g_get_static_int_field_count;
  if (field != NULL && field == g_sdk_int_field_id) return g_fake_sdk_int;
  if (field != NULL && field == g_icon_field_id) return g_fake_icon_id;
  return 0;
}

static void* fake_get_object_class(void* env, void* obj) {
  (void)env;
  g_get_object_class_arg = obj;
  // C7：类对象的类是 java/lang/Class；普通对象沿用旧行为（以活动类代指）。
  if (fake_is_class_object(obj)) return FAKE_JAVA_LANG_CLASS;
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

// D-INT-45: RegisterNatives. A failed call (g_register_natives_ret
// != 0) records nothing, like ART: a failed registration binds no
// method. On success every entry is recorded (clazz, name, signature,
// function pointer) for the registration-table assertions and for
// fake_art_resolve below.
static int32_t fake_register_natives(void* env, void* clazz,
                                     const void* methods, int32_t n) {
  (void)env;
  if (g_register_natives_ret != 0) return g_register_natives_ret;
  const FakeJNINativeMethod* m = (const FakeJNINativeMethod*)methods;
  for (int32_t i = 0; i < n; ++i) {
    if (g_register_natives_count >= MAX_REG_NATIVES) break;
    int k = g_register_natives_count++;
    g_reg_native_clazz[k] = clazz;
    snprintf(g_reg_native_names[k], sizeof(g_reg_native_names[k]), "%s",
             m[i].name);
    snprintf(g_reg_native_sigs[k], sizeof(g_reg_native_sigs[k]), "%s",
             m[i].signature);
    g_reg_native_fns[k] = m[i].fn_ptr;
  }
  return 0;
}

// Model of ART's by-name native lookup on device (D-INT-45): the device
// resolves a native method ONLY when it was registered with
// RegisterNatives. The Java_* short-name symbols in the .so are
// invisible to it (android_dlopen_ext load path, no System.loadLibrary),
// so before registration this returns NULL -- the twelfth retest's
// UnsatisfiedLinkError -- and after registration it returns the
// registered C function pointer.
static void* fake_art_resolve(void* clazz, const char* name,
                              const char* sig) {
  for (int i = 0; i < g_register_natives_count; ++i) {
    if (g_reg_native_clazz[i] == clazz &&
        strcmp(g_reg_native_names[i], name) == 0 &&
        strcmp(g_reg_native_sigs[i], sig) == 0)
      return g_reg_native_fns[i];
  }
  return NULL;
}

// Index of the first registration of (clazz, name, sig) at or after
// `from`, or -1. The table is cumulative across inits (ART never
// unregisters), so per-pass assertions must scope the search with the
// pass's start index instead of asking the whole table.
static int find_reg_entry(void* clazz, const char* name, const char* sig,
                          int from) {
  for (int i = from; i < g_register_natives_count; ++i) {
    if (g_reg_native_clazz[i] == clazz &&
        strcmp(g_reg_native_names[i], name) == 0 &&
        strcmp(g_reg_native_sigs[i], sig) == 0)
      return i;
  }
  return -1;
}

static void fake_set_long_field(void* env, void* obj, void* field,
                                int64_t value) {
  (void)env;
  g_set_long_field_obj = obj;
  g_set_long_field_id = field;
  g_set_long_field_value = value;
  ++g_set_long_field_count;
}

// D-INT-66: fake carrier field accessors (Get/Set*Field slots 95,
// 100, 104, 109). The get fakes return a configured value; the set
// fakes record (obj, field, value) for the assertions.
static void* g_get_object_field_obj;
static void* g_get_object_field_id;
static int g_get_object_field_count;
static void* g_get_object_field_ret;
static int32_t g_get_int_field_ret;
static void* g_get_int_field_obj;
static void* g_get_int_field_id;
static int g_get_int_field_count;
static void* g_set_object_field_obj;
static void* g_set_object_field_id;
static void* g_set_object_field_value;
static int g_set_object_field_count;
static void* g_set_int_field_obj;
static void* g_set_int_field_id;
static int32_t g_set_int_field_value;
static int g_set_int_field_count;

static void* fake_get_object_field(void* env, void* obj, void* field) {
  (void)env;
  g_get_object_field_obj = obj;
  g_get_object_field_id = field;
  ++g_get_object_field_count;
  return g_get_object_field_ret;
}

static int32_t fake_get_int_field(void* env, void* obj, void* field) {
  (void)env;
  g_get_int_field_obj = obj;
  g_get_int_field_id = field;
  ++g_get_int_field_count;
  return g_get_int_field_ret;
}

static void fake_set_object_field(void* env, void* obj, void* field,
                                  void* value) {
  (void)env;
  g_set_object_field_obj = obj;
  g_set_object_field_id = field;
  g_set_object_field_value = value;
  ++g_set_object_field_count;
}

static void fake_set_int_field(void* env, void* obj, void* field,
                               int32_t value) {
  (void)env;
  g_set_int_field_obj = obj;
  g_set_int_field_id = field;
  g_set_int_field_value = value;
  ++g_set_int_field_count;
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

// ExceptionDescribe (index 16): prints the pending exception; does
// NOT clear it. Counted so tests can assert failures are described,
// not swallowed (D-INT-42).
static void fake_exception_describe(void* env) {
  (void)env;
  ++g_exception_describe_count;
}

static void fake_delete_local_ref(void* env, void* obj) {
  (void)env;
  (void)obj;
  ++g_delete_local_ref_count;
}

// D-INT-47: DeleteGlobalRef (slot 22) -- the destroy hook drops the
// receiver's global ref after unregistering it.
static void fake_delete_global_ref(void* env, void* obj) {
  (void)env;
  ++g_delete_global_ref_count;
  g_delete_global_ref_obj = obj;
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

static void* fake_call_object_method(void* env, void* obj, void* method,
                                     void* arg0, void* arg1,
                                     int32_t arg2) {
  (void)env;
  (void)obj;
  ++g_call_object_count;
  g_call_object_method = method;
  g_call_object_arg0 = arg0;
  g_call_object_arg1 = arg1;
  g_call_object_arg2 = arg2;
  // D-INT-42: the activity's ClassLoader path. These branches come
  // first: the mids are recorded pointers, so they win over the
  // hardcoded cache-slot ids below even if the numbers collide.
  if (method != NULL && method == g_getclassloader_mid) return FAKE_LOADER;
  if (method != NULL && method == g_loadclass_mid) {
    ++g_loadclass_count;
    // D-INT-45: loadClass failure control -- NULL with a pending
    // exception, modelling a DEX with no receiver class.
    if (g_loadclass_fail) {
      g_exception_pending = 1;
      return NULL;
    }
    // Snapshot the receiver binary name: it is the most recent
    // NewStringUTF argument at the time loadClass is called.
    size_t n = strlen(g_new_string_utf_arg);
    if (n >= sizeof(g_loadclass_name)) n = sizeof(g_loadclass_name) - 1;
    memcpy(g_loadclass_name, g_new_string_utf_arg, n);
    g_loadclass_name[n] = '\0';
    if (g_loadclass_history_count < 16) {
      memcpy(g_loadclass_history[g_loadclass_history_count],
             g_loadclass_name, n + 1);
      ++g_loadclass_history_count;
    }
    // 第 3 段 W5：按载体后缀返回不同的 fake 类对象（注册断言借此
    // 区分各载体类；未知名沿用旧行为，返回接收器类）。
    const char* lname = g_new_string_utf_arg;
    if (lname != NULL) {
      if (strstr(lname, ".TieDirectWebViewClient") != NULL)
        return FAKE_WEBVIEW_CLIENT_CLASS;
      if (strstr(lname, ".TieDirectWebChromeClient") != NULL)
        return FAKE_WEBCHROME_CLIENT_CLASS;
      if (strstr(lname, ".TieDirectTtsInitListener") != NULL)
        return FAKE_TTS_INIT_CLASS;
      if (strstr(lname, ".TieDirectTtsProgressListener") != NULL)
        return FAKE_TTS_PROGRESS_CLASS;
      if (strstr(lname, ".TieDirectOverlayListener") != NULL)
        return FAKE_OVERLAY_CLASS;
      if (strstr(lname, ".JsBridge") != NULL) return FAKE_JS_CLASS;
    }
    return FAKE_RECEIVER_CLASS;
  }
  // D-INT-46: registerReceiver overloads. The 3-arg call (API 34+)
  // succeeds only with an exported-ness flag (RECEIVER_EXPORTED 2 or
  // RECEIVER_NOT_EXPORTED 4); flags == 0 throws SecurityException on
  // device, exactly like the 2-arg call. The 2-arg call throws
  // SecurityException for a non-system broadcast on API 34+
  // (g_register_receiver_2arg_throws) and succeeds on older devices.
  // arg2 is read only on the 3-arg branch: the 1-arg and 2-arg
  // callers never invoke this mid, so the extra register is garbage
  // there and never read -- same as the real varargs JNI slot.
  if (method != NULL && method == g_reg_recv_3arg_mid) {
    g_reg_recv_3arg_used = 1;
    g_reg_recv_flags = arg2;
    if ((arg2 & (2 | 4)) == 0) {
      g_exception_pending = 1;
    }
    return NULL;  // no sticky broadcast
  }
  if (method != NULL && method == g_reg_recv_2arg_mid) {
    g_reg_recv_2arg_used = 1;
    if (g_register_receiver_2arg_throws) {
      g_exception_pending = 1;
    }
    return NULL;  // no sticky broadcast
  }
  // D-INT-46: match the CURRENT cached method ids, not the first
  // fill's constants (0x3005/0x3006): a cache refill mints fresh ids,
  // and the old constants made the activity-result data path work
  // only before the first refill.
  if (__td_jni_method_5 != NULL && method == __td_jni_method_5)
    return FAKE_URI;  // Intent.getData
  if (__td_jni_method_6 != NULL && method == __td_jni_method_6)
    return FAKE_URI_STR;  // Uri.toString
  // 第 3 段 W6：WebView.getUrl（进度事件的懒解析）返回同一假网址。
  if (method != NULL && method == g_geturl_mid) return FAKE_URI_STR;
  // 第 3 件：getPackageName 返回包名字符串（发送广播的 setPackage 用）。
  if (method != NULL && method == g_getpackagename_mid) return FAKE_PKG_JSTR;
  if (method != NULL && method == g_getname_mid) {
    // C7：Class.getName 只能在 Class 对象上调用；在异常对象等非 Class
    // 对象上调用是错的（ART 语义；旧 fake 不分对象一律返回类名）。
    if (!fake_is_class_object(obj)) {
      g_exception_pending = 1;
      return NULL;
    }
    return FAKE_CLASS_NAME_JSTR;  // Class.getName
  }
  // 第 4 阶段 B1-1：通知任务形态的调用分发。
  if (method != NULL && method == g_get_system_service_mid)
    return FAKE_NOTIFICATION_MANAGER;  // getSystemService("notification")
  if (method != NULL && method == g_build_mid)
    return FAKE_NOTIFICATION;  // Builder.build()
  // Builder.setContentTitle/Text 与 setSmallIcon 返 Builder 本身
  // （setSmallIcon 经 CallObjectMethod 调，int 首参落在 arg0 寄存器里，
  // 与 CallIntMethod 的 g_call_int_arg 同款固定原型变参模型）。
  if (method != NULL && method == g_set_title_mid) return obj;
  if (method != NULL && method == g_set_text_mid) return obj;
  if (method != NULL && method == g_set_icon_mid) {
    g_set_icon_id = (int32_t)(intptr_t)arg0;
    return obj;
  }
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

// W5/W6 builtins: the runtime calls these through fixed prototypes
// over the varargs JNI slots; the fakes take the same fixed shapes.
static int32_t fake_call_int_method(void* env, void* obj, void* method,
                                    void* arg) {
  (void)env;
  ++g_call_int_count;
  g_call_int_obj = obj;
  g_call_int_method = method;
  g_call_int_arg = arg;
  // D-INT-80: KeyEvent.getKeyCode reads its own return value, so a
  // key test can set action and code independently (getAction still
  // returns g_call_int_ret).
  if (method != NULL && method == g_getkeycode_mid) return g_key_code_ret;
  // 第 4 阶段 C10：speak 抛异常场景（同 g_raise_exception_in_call_void）。
  if (g_raise_exception_in_call_int) g_exception_pending = 1;
  return g_call_int_ret;
}

static void fake_call_void_method(void* env, void* obj, void* method,
                                  void* arg0, int32_t arg1) {
  (void)env;
  ++g_call_void_count;
  g_call_void_obj = obj;
  g_call_void_method = method;
  g_call_void_arg0 = arg0;
  g_call_void_arg1 = arg1;
  // 第 4 阶段 B1-1：通知任务形态的 void 调用分发。createNotificationChannel
  // 失败注入时挂起异常（-2 场景）；notify 经 (int, Object) 固定原型调，
  // int 首参落在 arg0 寄存器里（与 CallIntMethod 的 g_call_int_arg 同款
  // 固定原型变参模型），Object 次参在 arg1 里只留低 32 位、不断言。
  if (method != NULL && method == g_create_channel_mid) {
    ++g_create_channel_count;
    g_create_channel_obj = arg0;
    if (g_create_channel_fail) g_exception_pending = 1;
  }
  if (method != NULL && method == g_notify_mid) {
    g_notify_called = 1;
    g_notify_id = (int32_t)(intptr_t)arg0;
    if (g_notify_throws) g_exception_pending = 1;
  }
  if (g_raise_exception_in_call_void) g_exception_pending = 1;
}

// 第 3 段 W6：CallFloatMethod（jni.h 槽 55）。悬浮窗触摸经它读
// MotionEvent.getX()/getY()；按方法 id 分发，读数由测试设定。
static float fake_call_float_method(void* env, void* obj, void* method) {
  (void)env;
  (void)obj;
  if (method != NULL && method == g_getx_mid) return g_float_x;
  if (method != NULL && method == g_gety_mid) return g_float_y;
  return 0.0f;
}

static void* fake_new_string_utf(void* env, const char* s) {
  (void)env;
  ++g_new_string_utf_count;
  if (s != NULL) {
    size_t n = strlen(s);
    if (n >= sizeof(g_new_string_utf_arg)) n = sizeof(g_new_string_utf_arg) - 1;
    memcpy(g_new_string_utf_arg, s, n);
    g_new_string_utf_arg[n] = '\0';
    if (strstr(s, "BOOT_COMPLETED") != NULL) return FAKE_ACTION_JSTR;
  }
  return FAKE_PERM_JSTR;
}

static void* fake_new_object(void* env, void* clazz, void* method,
                             void* arg0, void* arg1, int32_t arg2) {
  (void)env;
  if (g_new_object_count < 4) {
    g_new_object_clazzes[g_new_object_count] = clazz;
    g_new_object_methods[g_new_object_count] = method;
  }
  ++g_new_object_count;
  g_new_object_clazz = clazz;
  g_new_object_method = method;
  g_new_object_arg = arg0;
  g_new_object_arg1 = arg1;
  g_new_object_arg2 = arg2;
  // 第 4 阶段 B1-1：通知渠道/Builder 构造快照（构造实参只在构造时
  // 可读：后续 NewObject 会覆盖 g_new_object_arg*，故按方法 id 快照；
  // 0 参 NewObject 调用（如接收器构造）的 arg0/1/2 是垃圾寄存器，
  // 只在渠道/Builder 分支里读，不影响其它断言）。
  if (method != NULL && method == g_channel_ctor_mid) {
    g_channel_ctor_called = 1;
    g_channel_ctor_arg0 = arg0;
    g_channel_ctor_arg1 = arg1;
    g_channel_ctor_arg2 = arg2;
  }
  if (method != NULL && method == g_builder_ctor_mid) {
    g_builder_ctor_called = 1;
    g_builder_ctor_arg0 = arg0;
  }
  // D-75 H1：失败注入——调用仍记一次，返回值改 NULL，模拟 Handler
  // 构造失败（td_ui_handler_create 须降级、不 panic；见
  // test_ui_handler_create_d75_h1 的 §D）。
  if (g_new_object_fail) return NULL;
  return FAKE_NEW_OBJ;
}

// D-75 H1: CallStaticObjectMethod（jni.h 槽 114）——Looper.getMainLooper()。
// 返回假主 looper；失败注入时返 NULL + 挂起异常（模拟取主 looper 失败）。
static void* fake_call_static_object_method(void* env, void* clazz,
                                            void* method) {
  (void)env;
  ++g_call_static_object_count;
  g_call_static_object_clazz = clazz;
  g_call_static_object_method = method;
  if (g_call_static_object_fail) {
    g_exception_pending = 1;
    return NULL;
  }
  return FAKE_LOOPER;
}

static void* fake_new_object_array(void* env, int32_t len, void* elem_class,
                                   void* init) {
  (void)env;
  (void)init;
  ++g_new_object_array_count;
  g_new_object_array_len = len;
  g_new_object_array_elem_class = elem_class;
  return FAKE_PERM_ARRAY;
}

static void fake_set_object_array_element(void* env, void* array,
                                          int32_t index, void* value) {
  (void)env;
  ++g_set_object_array_count;
  g_set_object_array_array = array;
  g_set_object_array_index = index;
  g_set_object_array_value = value;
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
  if (g_get_env_ret != 0) return g_get_env_ret;
  // 第 4 阶段 C6：工作池/独立线程模式下，非主线程视为未 attach。
  if (g_get_env_detach_nonmain &&
      !pthread_equal(pthread_self(), g_main_tid))
    return -2;  // JNI_EDETACHED
  *env = g_fake_jni_env_obj;
  return 0;  // JNI_OK
}

// JavaVMAttachArgs layout (NDK jni.h): {jint version, const char*
// name, jobject group} — version at 0, name at 8, group at 16.
typedef struct {
  int32_t version;
  const char* name;
  void* group;
} FakeAttachArgs;

static int32_t fake_attach(void* vm, void** env, void* args) {
  (void)vm;
  ++g_attach_count;
  g_attach_args = args;
  if (args != NULL) {
    const FakeAttachArgs* a = (const FakeAttachArgs*)args;
    g_attach_args_version = a->version;
    g_attach_args_name = a->name;
  }
  if (g_attach_ret != 0) return g_attach_ret;
  *env = g_fake_jni_env_obj;
  return 0;
}

static int32_t fake_detach(void* vm) {
  (void)vm;
  ++g_jni_detach_count;
  return 0;
}

static void setup_fake_jni(void) {
  // 第 4 阶段 C6：主线程身份（fake_get_env 的非主线程模式用）。
  g_main_tid = pthread_self();
  memset(g_env_table, 0, sizeof(g_env_table));
  g_env_table[6] = fake_find_class;
  g_env_table[15] = fake_exception_occurred;
  g_env_table[16] = fake_exception_describe;
  g_env_table[17] = fake_exception_clear;
  g_env_table[21] = fake_new_global_ref;
  g_env_table[22] = fake_delete_global_ref;  // D-INT-47
  g_env_table[23] = fake_delete_local_ref;
  g_env_table[24] = fake_is_same_object;  // B2-1 (S4-B2-1 (a))
  g_env_table[28] = fake_new_object;
  g_env_table[31] = fake_get_object_class;
  g_env_table[33] = fake_get_method_id;
  g_env_table[34] = fake_call_object_method;
  g_env_table[37] = fake_call_boolean_method;
  g_env_table[49] = fake_call_int_method;
  g_env_table[55] = fake_call_float_method;  // 第 3 段 W6：getX/getY
  g_env_table[61] = fake_call_void_method;
  g_env_table[94] = fake_get_field_id;
  g_env_table[95] = fake_get_object_field;  // D-INT-66
  g_env_table[100] = fake_get_int_field;    // D-INT-66
  g_env_table[104] = fake_set_object_field;  // D-INT-66
  g_env_table[109] = fake_set_int_field;     // D-INT-66
  g_env_table[110] = fake_set_long_field;
  g_env_table[113] = fake_get_static_method_id;  // D-INT-46
  g_env_table[114] = fake_call_static_object_method;  // D-75 H1
  g_env_table[144] = fake_get_static_field_id;  // 第 4 阶段 B1-1
  g_env_table[150] = fake_get_static_int_field;  // 第 4 阶段 B1-1
  g_env_table[167] = fake_new_string_utf;
  g_env_table[168] = fake_get_string_utf_length;
  g_env_table[169] = fake_get_string_utf_chars;
  g_env_table[170] = fake_release_string_utf_chars;
  g_env_table[171] = fake_get_array_length;
  g_env_table[172] = fake_new_object_array;
  g_env_table[173] = fake_get_object_array_element;
  g_env_table[174] = fake_set_object_array_element;
  g_env_table[187] = fake_get_int_array_elements;
  g_env_table[195] = fake_release_int_array_elements;
  g_env_table[215] = fake_register_natives;  // D-INT-45
  memset(g_vm_table, 0, sizeof(g_vm_table));
  g_vm_table[4] = fake_attach;
  g_vm_table[5] = fake_detach;
  g_vm_table[6] = fake_get_env;
  g_vm_obj = g_vm_table;
  memset(g_fake_jni_env_obj, 0, sizeof(g_fake_jni_env_obj));
  g_fake_jni_env_obj[0] = g_env_table;
  g_get_env_ret = 0;
  g_attach_ret = 0;
  g_attach_args = NULL;
  g_attach_args_version = 0;
  g_attach_args_name = NULL;
  // D-INT-46: the static-probe recording is per test (reset here, not
  // cumulative like the GetMethodID recording): the arrays hold 16
  // entries and the tests scope their assertions with in-test
  // before/after deltas, so entries from earlier tests must not push
  // this test's probes past the array.
  // D-INT-47: same per-test reset for the unregisterReceiver probe.
  g_unregister_mid = NULL;
  g_unregister_sig = NULL;
  g_get_static_method_count = 0;
  memset(g_get_static_method_names, 0,
         sizeof(g_get_static_method_names));
  memset(g_get_static_method_sigs, 0, sizeof(g_get_static_method_sigs));
  memset(g_get_static_method_clazzes, 0,
         sizeof(g_get_static_method_clazzes));
  memset(g_get_static_method_rets, 0, sizeof(g_get_static_method_rets));
  // D-INT-46: registerReceiver overload model -- default is the API
  // 34+ device (3-arg overload present, 2-arg call throws).
  g_register_receiver_3arg_missing = 0;
  // Stage-3 W2: exception class-name override (default activity name).
  g_fake_class_name_override = NULL;
  g_get_method_id_null_count = 0;
  g_register_receiver_2arg_throws = 1;
  g_reg_recv_2arg_mid = NULL;
  g_reg_recv_3arg_mid = NULL;
  g_reg_recv_2arg_used = 0;
  g_reg_recv_3arg_used = 0;
  g_reg_recv_flags = 0;
  g_call_object_arg2 = 0;
  // 第 3 段 W5：loadClass 名称历史按测试清零（与静态探查记录同例）。
  g_loadclass_history_count = 0;
  memset(g_loadclass_history, 0, sizeof(g_loadclass_history));
  // 第 3 段 W6：FindClass 记录同样按测试清零——记录数组只存 16
  // 项，一轮全量跑下来多次缓存填充（每次 13 槽）早把它顶满，
  // find_class_ret("java/lang/String") 之类的本测试内查找会因
  // 旧测试的记录占满而返回 NULL（test_permission_builtins 的
  // 回归）。与静态探查记录同例。
  g_find_class_count = 0;
  memset(g_find_class_names, 0, sizeof(g_find_class_names));
  memset(g_find_class_rets, 0, sizeof(g_find_class_rets));
  // D-75 H1：静态对象调用记录与失败注入按测试清零（与静态探查记录
  // 同例；NewObject 计数不清零——旧测试显式清零后按增量断言）。
  g_call_static_object_count = 0;
  g_call_static_object_clazz = NULL;
  g_call_static_object_method = NULL;
  g_call_static_object_fail = 0;
  g_getmainlooper_mid = NULL;
  g_new_object_fail = 0;
  // 第 4 阶段 B1-1：通知任务形态的 fake 探针按测试清零（与静态探查
  // 记录同例；SDK/图标默认值复位，场景内再改）。
  g_get_system_service_mid = NULL;
  g_create_channel_mid = NULL;
  g_channel_ctor_mid = NULL;
  g_builder_ctor_mid = NULL;
  g_set_title_mid = NULL;
  g_set_text_mid = NULL;
  g_set_icon_mid = NULL;
  g_build_mid = NULL;
  g_notify_mid = NULL;
  g_create_channel_count = 0;
  g_create_channel_fail = 0;
  g_create_channel_obj = NULL;
  g_notify_called = 0;
  g_notify_id = -1;
  g_notify_throws = 0;
  g_set_icon_id = -1;
  g_channel_ctor_called = 0;
  g_channel_ctor_arg0 = NULL;
  g_channel_ctor_arg1 = NULL;
  g_channel_ctor_arg2 = -1;
  g_builder_ctor_called = 0;
  g_builder_ctor_arg0 = NULL;
  g_get_static_field_count = 0;
  g_get_static_field_fail = 0;
  memset(g_get_static_field_names, 0, sizeof(g_get_static_field_names));
  memset(g_get_static_field_sigs, 0, sizeof(g_get_static_field_sigs));
  memset(g_get_static_field_rets, 0, sizeof(g_get_static_field_rets));
  g_sdk_int_field_id = NULL;
  g_icon_field_id = NULL;
  g_fake_sdk_int = 34;
  g_fake_icon_id = 17301543;
  g_get_static_int_field_count = 0;
  g_new_object_arg1 = NULL;
  g_new_object_arg2 = 0;
}

// FindClass return value recorded for `name` (NULL when never looked
// up). The W5/W6 tests use it to identify the receiver class object.
static void* find_class_ret(const char* name) {
  for (int i = 0; i < g_find_class_count && i < 16; ++i)
    if (g_find_class_names[i] != NULL &&
        strcmp(g_find_class_names[i], name) == 0)
      return g_find_class_rets[i];
  return NULL;
}

// 第 3 段 W5：loadClass 是否加载过该点分名（查本次测试的历史）。
static int loadclass_saw(const char* name) {
  for (int i = 0; i < g_loadclass_history_count; ++i)
    if (strcmp(g_loadclass_history[i], name) == 0) return 1;
  return 0;
}

// How many times FindClass was asked for `name` at all (D-INT-42:
// distinguishes "never looked up" from "looked up and failed").
static int find_class_call_count(const char* name) {
  int n = 0;
  for (int i = 0; i < g_find_class_count && i < 16; ++i)
    if (g_find_class_names[i] != NULL &&
        strcmp(g_find_class_names[i], name) == 0)
      ++n;
  return n;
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
  float x;  // 第 3 段 W6：触摸坐标（AMotionEvent_getX/getY 读数）
  float y;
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

// 第 3 段 W6：触摸事件走 NDK 的 AMotionEvent_*（与 td_runtime.c 的
// weak 声明同签名；action 取低字节，高字节是指针索引，运行时侧
// 掩码）。
int32_t AMotionEvent_getAction(const AInputEvent* event) {
  return ((const FakeEvent*)event)->action;
}

float AMotionEvent_getX(const AInputEvent* event, size_t pointer_index) {
  (void)pointer_index;
  return ((const FakeEvent*)event)->x;
}

float AMotionEvent_getY(const AInputEvent* event, size_t pointer_index) {
  (void)pointer_index;
  return ((const FakeEvent*)event)->y;
}

void ANativeActivity_finish(ANativeActivity* activity) {
  ++g_activity_finish_count;
  g_activity_finish_arg = activity;
}

// D-INT-69: fake ANativeWindow (strong stubs for the runtime's weak
// ANativeWindow_* declarations; struct layouts copied from the NDK
// headers, same as td_runtime.c's host stand-ins).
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

typedef struct FakeWindow {
  int32_t width;
  int32_t height;
  int32_t format;
  int32_t stride;
  int32_t lock_ret;  // 0 = ok, nonzero = lock fails
  uint32_t pixels[64];  // backing store (4x4 RGBA / 8x4 RGB565)
} FakeWindow;

static FakeWindow g_fake_window;
static int g_window_lock_count;
static int g_window_unlock_count;

int32_t ANativeWindow_getWidth(ANativeWindow* window) {
  return ((const FakeWindow*)window)->width;
}

int32_t ANativeWindow_getHeight(ANativeWindow* window) {
  return ((const FakeWindow*)window)->height;
}

int32_t ANativeWindow_getFormat(ANativeWindow* window) {
  return ((const FakeWindow*)window)->format;
}

// D-INT-78: stub for ANativeWindow_setBuffersGeometry. Records the
// call (count + last args) and mutates the fake window's format, the
// way the real call changes what a later getFormat reports.
static int g_window_set_geometry_count;
static int32_t g_window_set_geometry_w;
static int32_t g_window_set_geometry_h;
static int32_t g_window_set_geometry_format;
static int g_window_set_geometry_ret;  // 0 = ok, nonzero = fail

int32_t ANativeWindow_setBuffersGeometry(ANativeWindow* window,
                                         int32_t width, int32_t height,
                                         int32_t format) {
  ++g_window_set_geometry_count;
  g_window_set_geometry_w = width;
  g_window_set_geometry_h = height;
  g_window_set_geometry_format = format;
  if (g_window_set_geometry_ret != 0) return g_window_set_geometry_ret;
  ((FakeWindow*)window)->format = format;
  return 0;
}

int32_t ANativeWindow_lock(ANativeWindow* window,
                           ANativeWindow_Buffer* outBuffer,
                           ARect* inOutDirtyBounds) {
  (void)inOutDirtyBounds;
  ++g_window_lock_count;
  FakeWindow* w = (FakeWindow*)window;
  if (w->lock_ret != 0) return w->lock_ret;
  outBuffer->width = w->width;
  outBuffer->height = w->height;
  outBuffer->stride = w->stride;
  outBuffer->format = w->format;
  outBuffer->bits = w->pixels;
  return 0;
}

void ANativeWindow_unlockAndPost(ANativeWindow* window) {
  (void)window;
  ++g_window_unlock_count;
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
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(g_get_env_count == 1);
  CHECK(g_attach_count == 0);  // GetEnv succeeded; no attach needed

  static const char* kClasses[13] = {
      "android/app/Activity", "android/content/Context",
      "android/app/Activity", "android/content/Context",
      "android/content/Intent", "android/content/Intent",
      "android/net/Uri", "android/content/IntentFilter",
      "android/view/MotionEvent", "android/app/Activity",
      "android/os/Handler", "android/os/Handler", "android/os/Looper"};
  static const char* kMethods[13] = {
      "requestPermissions", "checkSelfPermission",
      "shouldShowRequestPermissionRationale", "registerReceiver",
      "getAction", "getData", "toString", "<init>", "getAction",
      "startActivityForResult", "<init>", "post", "getMainLooper"};
  static const char* kSigs[13] = {
      "([Ljava/lang/String;I)V", "(Ljava/lang/String;)I",
      "(Ljava/lang/String;)Z",
      "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)"
      "Landroid/content/Intent;",
      "()Ljava/lang/String;", "()Landroid/net/Uri;",
      "()Ljava/lang/String;", "(Ljava/lang/String;)V", "()I",
      "(Landroid/content/Intent;I)V", "(Landroid/os/Looper;)V",
      "(Ljava/lang/Runnable;)Z", "()Landroid/os/Looper;"};
  CHECK(g_find_class_count == 13);
  // D-75 H1：13 个槽位里 12 个走 GetMethodID（0-11），1 个走
  // GetStaticMethodID（12 getMainLooper，静态方法）。
  CHECK(g_get_method_count == 12);
  CHECK(g_get_static_method_count == 1);
  for (int i = 0; i < 10; ++i) {
    CHECK(g_find_class_names[i] != NULL &&
          strcmp(g_find_class_names[i], kClasses[i]) == 0);
    CHECK(g_get_method_names[i] != NULL &&
          strcmp(g_get_method_names[i], kMethods[i]) == 0);
    CHECK(g_get_method_sigs[i] != NULL &&
          strcmp(g_get_method_sigs[i], kSigs[i]) == 0);
    CHECK(td_jni_cached_class(i) == (void*)(uintptr_t)(0x2000 + i));
    CHECK(td_jni_cached_method(i) == (void*)(uintptr_t)(0x3000 + i));
  }
  // D-75 H1 槽位（FindClass 计数的 10/11/12 号调用，类全局引用
  // 0x200A/0x200B/0x200C；<init>/post 的方法 id 经 GetMethodID 得
  // 0x300A/0x300B，getMainLooper 的经 GetStaticMethodID 得 0x5000）。
  for (int i = 10; i < 13; ++i) {
    CHECK(g_find_class_names[i] != NULL &&
          strcmp(g_find_class_names[i], kClasses[i]) == 0);
    CHECK(td_jni_cached_class(i) == (void*)(uintptr_t)(0x2000 + i));
  }
  CHECK(g_get_method_names[10] != NULL &&
        strcmp(g_get_method_names[10], "<init>") == 0);
  CHECK(g_get_method_sigs[10] != NULL &&
        strcmp(g_get_method_sigs[10], "(Landroid/os/Looper;)V") == 0);
  CHECK(td_jni_cached_method(10) == (void*)(uintptr_t)0x300A);
  CHECK(g_get_method_names[11] != NULL &&
        strcmp(g_get_method_names[11], "post") == 0);
  CHECK(g_get_method_sigs[11] != NULL &&
        strcmp(g_get_method_sigs[11], "(Ljava/lang/Runnable;)Z") == 0);
  CHECK(td_jni_cached_method(11) == (void*)(uintptr_t)0x300B);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_HANDLER_INIT) != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST) != NULL);
  CHECK(g_get_static_method_names[0] != NULL &&
        strcmp(g_get_static_method_names[0], "getMainLooper") == 0);
  CHECK(g_get_static_method_sigs[0] != NULL &&
        strcmp(g_get_static_method_sigs[0], "()Landroid/os/Looper;") == 0);
  CHECK(g_getmainlooper_mid != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER) ==
        g_getmainlooper_mid);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER) ==
        (void*)(uintptr_t)0x5000);
  CHECK(td_jni_cached_class(-1) == NULL);
  // 第 3 段 W5：槽 8（MotionEvent.getAction）已是合法槽；第 3 段
  // W6：槽 9（Activity.startActivityForResult）亦然；D-75 H1：槽
  // 10-12（Handler/Looper）亦然，越界自 13 起。
  CHECK(td_jni_cached_class(8) != NULL);
  CHECK(td_jni_cached_method(8) != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_MOTION_EVENT_GET_ACTION) != NULL);
  CHECK(td_jni_cached_class(9) != NULL);
  CHECK(td_jni_cached_method(9) != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_START_ACTIVITY_FOR_RESULT) !=
        NULL);
  CHECK(td_jni_cached_class(13) == NULL);
  CHECK(td_jni_cached_method(13) == NULL);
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
  static FakeEvent back_down = {1, 0, 4, 0.0f, 0.0f};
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

  // D-INT-64: second entry in the same process — td_input_init for
  // the new activity instance must reset the BACK guard, or the new
  // instance can never finish via BACK (V19 second-entry ANR: BACK
  // pressed twice, no finish, no onDestroy, app stuck). The guard is
  // per-instance; the JNI cache / native registration stay
  // process-scoped and are not reset here.
  static ANativeActivity g_fake_activity2;
  static ANativeActivityCallbacks g_fake_callbacks2;
  memset(&g_fake_callbacks2, 0, sizeof(g_fake_callbacks2));
  memset(&g_fake_activity2, 0, sizeof(g_fake_activity2));
  g_fake_activity2.callbacks = &g_fake_callbacks2;
  g_fake_activity2.clazz = FAKE_ACTIVITY_OBJ;
  td_input_init(&g_fake_activity2);
  CHECK(g_fake_callbacks2.onInputQueueCreated ==
        td_on_input_queue_created);
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 2);  // finish called again
  CHECK(g_activity_finish_arg == &g_fake_activity2);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // BACK up, another key, and motion: no finish, finished unconsumed.
  static FakeEvent back_up = {1, 1, 4, 0.0f, 0.0f};
  static FakeEvent other_key = {1, 0, 66, 0.0f, 0.0f};
  static FakeEvent motion = {2, 0, 0, 0.0f, 0.0f};
  g_event_script[0] = &back_up;
  g_event_script[1] = &other_key;
  g_event_script[2] = &motion;
  g_event_script_len = 3;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 2);  // D-INT-64: still 2
  CHECK(g_finish_event_count == 3);
  CHECK(g_finish_event_handled == 0);

  // Pre-dispatched event: skipped without finishEvent.
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_predispatch_ret = 1;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 2);  // not finished again
  CHECK(g_finish_event_count == 0);
  g_predispatch_ret = 0;

  // D-INT-62: getEvent 返回 >= 0 但事件为 NULL 时，td_on_input 须
  // 立即返回（break），不能原地 continue 死循环。旧代码在此分支
  // 不消耗任何事件、只等 getEvent 变负值，一旦该分支被触发即主
  // 线程空转、按键无响应（V19 ANR 症状）。NULL 事件不调
  // finishEvent；且 break 须停住本次排空——脚本里的后一个
  // back_down 本次不处理（下次 looper 再调时才处理），以此证明
  // break 确实发生（旧代码 continue 会继续处理它）。
  g_event_script[0] = NULL;
  g_event_script[1] = &back_down;
  g_event_script_len = 2;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_finish_event_count == 0);
  CHECK(g_activity_finish_count == 2);  // not finished again

  // Queue destroyed: detach; the pump then no-ops.
  td_on_input_queue_destroyed(&g_fake_activity, FAKE_QUEUE);
  CHECK(g_detach_count == 1);
  CHECK(g_detach_queue == FAKE_QUEUE);
  g_event_script[0] = &back_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == 2);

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

// 第 3 段 W6：输入泵分发断言用的按事件号分流处理器——每个处理
// 器只记自己事件号的调用次数（handler_record 不区分事件号，无
// 法证明按键/触摸分发落到了正确的事件号上）。
static int g_ev_calls[32];
#define DEF_EV_HANDLER(num) \
  static int64_t handler_ev##num(void* h, int64_t a0, int64_t a1, \
                                 int64_t a2, int64_t a3, int64_t a4, \
                                 int64_t a5, int64_t a6) { \
    (void)h; \
    (void)a2; \
    (void)a3; \
    (void)a4; \
    (void)a5; \
    (void)a6; \
    g_h_args[0] = a0; \
    g_h_args[1] = a1; \
    ++g_ev_calls[num]; \
    return a0 + a1; \
  }
DEF_EV_HANDLER(5)
DEF_EV_HANDLER(6)
DEF_EV_HANDLER(7)
DEF_EV_HANDLER(8)
DEF_EV_HANDLER(9)

// 第 3 段 W6：输入泵的按键/触摸分发（设计 §7.1）。KEY DOWN/UP
// （除 BACK 外）分发到 #按键按下/#按键抬起（事件 5/6，参数为按键
// 码）；MOTION DOWN/MOVE/UP 分发到 #触摸按下/移动/抬起（事件
// 7/8/9，参数为截断后的整数坐标）。handled 取处理块返回值；无订
// 阅时为 0。BACK 键退出不变（D-INT-26，见 test_input_pump）。
static void test_input_pump_w6(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString cls = make_class_name("示例.应用.主窗口");

  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  td_on_input_queue_created(&g_fake_activity, FAKE_QUEUE);
  td_set_activity_handle(h1);
  td_event_register(h1, &cls, TD_EVENT_KEY_DOWN, (void*)handler_ev5);
  td_event_register(h1, &cls, TD_EVENT_KEY_UP, (void*)handler_ev6);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_DOWN, (void*)handler_ev7);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_MOVE, (void*)handler_ev8);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_UP, (void*)handler_ev9);
  memset(g_ev_calls, 0, sizeof(g_ev_calls));
  g_predispatch_ret = 0;

  // KEY DOWN 66 -> event 5, arg keyCode; handled = 1 (handler
  // returns a0 + a1 = 66).
  static FakeEvent key_down = {1, 0, 66, 0.0f, 0.0f};
  g_event_script[0] = &key_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[5] == 1);
  CHECK(g_h_args[0] == 66);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // KEY UP 67 -> event 6.
  static FakeEvent key_up = {1, 1, 67, 0.0f, 0.0f};
  g_event_script[0] = &key_up;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[6] == 1);
  CHECK(g_h_args[0] == 67);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // MOTION DOWN (120.7, 80.9) -> event 7, truncated (120, 80).
  static FakeEvent touch_down = {2, 0, 0, 120.7f, 80.9f};
  g_event_script[0] = &touch_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[7] == 1);
  CHECK(g_h_args[0] == 120);
  CHECK(g_h_args[1] == 80);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // MOTION MOVE (130.2, 90.1) -> event 8.
  static FakeEvent touch_move = {2, 2, 0, 130.2f, 90.1f};
  g_event_script[0] = &touch_move;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[8] == 1);
  CHECK(g_h_args[0] == 130);
  CHECK(g_h_args[1] == 90);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // MOTION UP (140.0, 100.0) -> event 9.
  static FakeEvent touch_up = {2, 1, 0, 140.0f, 100.0f};
  g_event_script[0] = &touch_up;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[9] == 1);
  CHECK(g_h_args[0] == 140);
  CHECK(g_h_args[1] == 100);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);

  // MOTION with pointer-index bits set (action 0x100 | DOWN): the
  // low byte wins, still event 7, coords (5, 6).
  static FakeEvent touch_down_idx = {2, 0x100, 0, 5.5f, 6.5f};
  g_event_script[0] = &touch_down_idx;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[7] == 2);
  CHECK(g_h_args[0] == 5);
  CHECK(g_h_args[1] == 6);
  CHECK(g_finish_event_handled == 1);

  // BACK DOWN: consumed and finishes. test_input_pump already
  // finished once, but this test called td_input_init for its own
  // (new) instance, which resets the guard (D-INT-64: the guard is
  // per-instance, not per-process — the old "already finished once,
  // no second finish" reading was the second-entry leak). No key
  // handler fires for it.
  int finish_before = g_activity_finish_count;
  static FakeEvent back_down2 = {1, 0, 4, 0.0f, 0.0f};
  g_event_script[0] = &back_down2;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_activity_finish_count == finish_before + 1);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);
  CHECK(g_ev_calls[5] == 1);

  // No subscription (handle cleared): the fire finds nothing,
  // handled = 0.
  td_set_activity_handle(NULL);
  g_event_script[0] = &key_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[5] == 1);  // still 1: nothing fired
  CHECK(g_finish_event_handled == 0);

  td_on_input_queue_destroyed(&g_fake_activity, FAKE_QUEUE);
  td_set_activity_handle(NULL);
}

// D-INT-67 探针：motion 到达即打 "input pump: motion event
// action=N"，被 preDispatch 消费则打 "input pump: motion event
// consumed by preDispatch"。主机已证实泵逻辑正确（W6 的 DOWN/MOVE/
// UP 分发），探针只为下次真机区分 (a) motion 没进队列与 (b)
// preDispatch 吃掉 motion；两条 log 行由 main 末尾断言。
static void test_input_pump_motion_probe(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString cls = make_class_name("示例.应用.主窗口");

  td_input_init(&g_fake_activity);
  td_on_input_queue_created(&g_fake_activity, FAKE_QUEUE);
  td_set_activity_handle(h1);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_DOWN, (void*)handler_ev7);
  memset(g_ev_calls, 0, sizeof(g_ev_calls));

  // MOTION DOWN, preDispatch 放行：event 7 分发一次，finish 一次。
  g_predispatch_ret = 0;
  static FakeEvent touch_down = {2, 0, 0, 120.7f, 80.9f};
  g_event_script[0] = &touch_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[7] == 1);
  CHECK(g_finish_event_count == 1);

  // MOTION DOWN, preDispatch 消费：不分发、不 finish（native_app_glue
  // 形态，框架已消费的事件不得再 finish），但探针 log 须打出
  // "consumed by preDispatch"。
  g_predispatch_ret = 1;
  g_event_script[0] = &touch_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_ev_calls[7] == 1);  // 仍为 1：未分发
  CHECK(g_finish_event_count == 0);  // 未 finish

  td_on_input_queue_destroyed(&g_fake_activity, FAKE_QUEUE);
  td_set_activity_handle(NULL);
}

// ---------------------------------------------------------------------------
// Native window lifecycle (D-INT-69).
// ---------------------------------------------------------------------------
static void test_native_window(void) {
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;

  // td_input_init installs the window callbacks (same idempotent
  // wiring as the input-queue pair).
  td_input_init(&g_fake_activity);
  CHECK(g_fake_callbacks.onNativeWindowCreated ==
        td_on_native_window_created);
  CHECK(g_fake_callbacks.onNativeWindowDestroyed ==
        td_on_native_window_destroyed);
  CHECK(g_fake_callbacks.onNativeWindowRedrawNeeded ==
        td_on_native_window_redraw_needed);
  CHECK(td_native_window() == NULL);

  // NULL window is a no-op.
  td_on_native_window_created(&g_fake_activity, NULL);
  CHECK(td_native_window() == NULL);

  // D-INT-75: created stores the window and draws NOTHING. The
  // opaque-black first frame was the V8 black-screen suspect; the
  // 15:01 log exonerated the redraw frame (only 1 frame line, at
  // creation, before the page finished, yet still black), so this
  // round removes the creation frame too as the decisive experiment:
  // if the WebView appears on device, the frame was the cover; if
  // still black, the frame is exonerated and the View/surface
  // plumbing is next. No lock/unlock, no fill, whatever the format.
  // D-INT-78: creation frame restored (the D-INT-75 experiment
  // exonerated it). RGBA_8888 4x4, stride 4: created stores the
  // window, locks, fills opaque black (0xFF000000), posts.
  memset(&g_fake_window, 0, sizeof(g_fake_window));
  g_fake_window.width = 4;
  g_fake_window.height = 4;
  g_fake_window.format = 1;  // RGBA_8888
  g_fake_window.stride = 4;
  g_window_lock_count = 0;
  g_window_unlock_count = 0;
  g_window_set_geometry_count = 0;
  for (int i = 0; i < 64; ++i) g_fake_window.pixels[i] = 0xDEADBEEFu;
  td_on_native_window_created(&g_fake_activity, &g_fake_window);
  CHECK(td_native_window() == (void*)&g_fake_window);
  CHECK(g_window_lock_count == 1);
  CHECK(g_window_unlock_count == 1);
  for (int i = 0; i < 16; ++i)
    CHECK(g_fake_window.pixels[i] == 0xFF000000u);
  // D-INT-78: the window format is set to RGBA_8888 on creation
  // (0, 0 keeps the size; format 1). Already RGBA here, so the
  // format is unchanged — but the call still happens.
  CHECK(g_window_set_geometry_count == 1);
  CHECK(g_window_set_geometry_w == 0);
  CHECK(g_window_set_geometry_h == 0);
  CHECK(g_window_set_geometry_format == 1);
  CHECK(g_fake_window.format == 1);

  // Redraw needed: no frame (D-INT-73) — only the stored pointer
  // is refreshed. The format is a property of the window, not of
  // a draw, so redraw does NOT re-set the geometry either.
  td_on_native_window_redraw_needed(&g_fake_activity, &g_fake_window);
  CHECK(td_native_window() == (void*)&g_fake_window);
  CHECK(g_window_lock_count == 1);
  CHECK(g_window_unlock_count == 1);
  for (int i = 0; i < 16; ++i)
    CHECK(g_fake_window.pixels[i] == 0xFF000000u);
  CHECK(g_window_set_geometry_count == 1);

  // RGB_565 8x4, stride 8: the D-INT-78 geometry call reformats
  // the window to RGBA_8888 BEFORE the draw (the device case:
  // 1216x2688 format 4 -> format 1), so the first frame fills as
  // RGBA (0xFF000000), not the RGB_565 all-zeros path.
  memset(&g_fake_window, 0, sizeof(g_fake_window));
  g_fake_window.width = 8;
  g_fake_window.height = 4;
  g_fake_window.format = 4;  // RGB_565
  g_fake_window.stride = 8;
  for (int i = 0; i < 64; ++i) g_fake_window.pixels[i] = 0xDEADBEEFu;
  td_on_native_window_created(&g_fake_activity, &g_fake_window);
  CHECK(g_window_lock_count == 2);
  CHECK(g_window_unlock_count == 2);
  for (int i = 0; i < 16; ++i)
    CHECK(g_fake_window.pixels[i] == 0xFF000000u);
  CHECK(g_window_set_geometry_count == 2);
  CHECK(g_window_set_geometry_format == 1);
  CHECK(g_fake_window.format == 1);

  // Unknown format: the geometry call normalizes it to RGBA_8888,
  // so the frame fills as RGBA (the unknown-format no-fill branch
  // in td_draw_first_frame is now only reachable when the weak
  // setBuffersGeometry symbol is missing — defense in depth).
  memset(&g_fake_window, 0, sizeof(g_fake_window));
  g_fake_window.width = 4;
  g_fake_window.height = 4;
  g_fake_window.format = 99;
  g_fake_window.stride = 4;
  for (int i = 0; i < 64; ++i) g_fake_window.pixels[i] = 0xDEADBEEFu;
  td_on_native_window_created(&g_fake_activity, &g_fake_window);
  CHECK(g_window_lock_count == 3);
  CHECK(g_window_unlock_count == 3);
  CHECK(g_fake_window.pixels[0] == 0xFF000000u);
  CHECK(g_window_set_geometry_count == 3);
  CHECK(g_fake_window.format == 1);

  // A lock that would fail: the lock IS attempted (once), no
  // unlock, no fill, no crash; the window is still stored. The
  // geometry call still happens first (it does not touch the
  // buffer).
  memset(&g_fake_window, 0, sizeof(g_fake_window));
  g_fake_window.width = 4;
  g_fake_window.height = 4;
  g_fake_window.format = 1;
  g_fake_window.stride = 4;
  g_fake_window.lock_ret = -11;
  td_on_native_window_created(&g_fake_activity, &g_fake_window);
  CHECK(g_window_lock_count == 4);
  CHECK(g_window_unlock_count == 3);
  CHECK(td_native_window() == (void*)&g_fake_window);
  CHECK(g_window_set_geometry_count == 4);
  CHECK(g_fake_window.format == 1);

  // Geometry failure is fail-open: a warning is logged, the window
  // is still stored, the format is left as-is — and the first frame
  // is then drawn in the ORIGINAL format (RGB_565 all-zeros path).
  memset(&g_fake_window, 0, sizeof(g_fake_window));
  g_fake_window.width = 4;
  g_fake_window.height = 4;
  g_fake_window.format = 4;  // RGB_565
  g_fake_window.stride = 4;
  g_window_set_geometry_ret = -22;
  for (int i = 0; i < 64; ++i) g_fake_window.pixels[i] = 0xDEADBEEFu;
  td_on_native_window_created(&g_fake_activity, &g_fake_window);
  CHECK(g_window_set_geometry_count == 5);
  CHECK(g_fake_window.format == 4);
  CHECK(td_native_window() == (void*)&g_fake_window);
  CHECK(g_window_lock_count == 5);
  CHECK(g_window_unlock_count == 4);
  // RGB_565 fill writes width*bpp = 8 bytes per row, 4 rows = 32
  // bytes = 8 uint32 entries; the rest keeps the poison.
  for (int i = 0; i < 8; ++i) CHECK(g_fake_window.pixels[i] == 0u);
  CHECK(g_fake_window.pixels[8] == 0xDEADBEEFu);
  g_window_set_geometry_ret = 0;

  // Destroyed clears the stored window; a different window does not.
  td_on_native_window_destroyed(&g_fake_activity, (void*)0x1234);
  CHECK(td_native_window() == (void*)&g_fake_window);
  td_on_native_window_destroyed(&g_fake_activity, &g_fake_window);
  CHECK(td_native_window() == NULL);
  td_on_native_window_destroyed(&g_fake_activity, NULL);
  CHECK(td_native_window() == NULL);
}

// ---------------------------------------------------------------------------
// Java->native forwarders (W3, §2.3) + request/receiver tables.
// ---------------------------------------------------------------------------
static void test_forwarders(void) {
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;

  // Broadcast with no receiver: logged and dropped, no fire.
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_ACTION_JSTR, NULL);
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

  // Broadcast: fire (handle, event 9) with the action text, and the
  // Intent in the second slot (第 3 段 W6：Extras 入事件包末槽）。
  CHECK(td_receiver_register(h1, 9,
                             "android.intent.action.BOOT_COMPLETED") == 1);
  td_event_register(h1, &cls, 9, (void*)handler_record);
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_ACTION_JSTR, FAKE_INTENT);
  CHECK(g_h_calls == 1);
  TdString* action_text = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(action_text != NULL);
  CHECK(action_text->data != NULL &&
        strcmp(action_text->data,
               "android.intent.action.BOOT_COMPLETED") == 0);
  CHECK(g_h_args[1] == (int64_t)FAKE_INTENT);
  CHECK(td_receiver_lookup("android.intent.action.BOOT_COMPLETED",
                           &lookup_handle, &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 9);

  // Activity result: fire (handle, event 6) with
  // (request_code, result_code, data text from getData/toString,
  // Intent in the fourth slot).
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
  CHECK(g_h_args[3] == (int64_t)FAKE_INTENT);

  // Activity result with NULL data: data slot is NULL.
  CHECK(td_request_register(TD_REQUEST_ACTIVITY_RESULT, 4, h1, 6) == 1);
  g_h_calls = 0;
  td_on_activity_result(env, NULL, 0, 4, 0, NULL);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[2] == 0);
  CHECK(g_h_args[3] == 0);

  // Unknown activity-result code: dropped.
  g_h_calls = 0;
  td_on_activity_result(env, NULL, 0, 99, 0, NULL);
  CHECK(g_h_calls == 0);
}

// Permission / broadcast builtins (W5/W6, stage-2 §3). Runs after
// test_forwarders (it needs the activity installed by the input-pump
// test and the JNI cache filled by test_jni_cache) and before
// test_request_table (the queue-full sub-test fills the table, then
// drains it again).
static TdString make_td_string(const char* s) {
  TdString t;
  t.vtable = NULL;
  t.len = (int64_t)strlen(s);
  t.data = s;
  return t;
}

static void test_permission_builtins(void) {
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  TdString perm = make_td_string("android.permission.CAMERA");
  TdString action = make_td_string("android.intent.action.BOOT_COMPLETED");

  // NULL guards: no crash, false.
  CHECK(td_request_permission(NULL, &perm, 5, 1) == 0);
  CHECK(td_request_permission(h1, NULL, 5, 1) == 0);
  CHECK(td_check_permission(NULL) == 0);
  CHECK(td_should_show_rationale(NULL) == 0);
  CHECK(td_register_receiver(NULL, &action, 9) == 0);
  CHECK(td_register_receiver(h1, NULL, 9) == 0);
  // 第 3 件：发送广播走当前活动（td_activity_jobject），传入句柄
  // 不用（与注销广播接收器同款 (void)handle），故 NULL 句柄仍成功；
  // NULL 动作返 0。
  CHECK(td_broadcast_send(NULL, &action) == 1);
  CHECK(td_broadcast_send(h1, NULL) == 0);

  // 第 3 件：发送广播——全路径（fake JNI）：Intent(action) 构造 +
  // setPackage(包名）+ Activity.sendBroadcast(intent)，返 1。
  g_exception_pending = 0;  // 前面的调用可能留有挂起异常，清掉
  {
    int fc0 = g_find_class_count;
    int nc0 = g_new_object_count;
    int vc0 = g_call_void_count;
    int oc0 = g_call_object_count;
    CHECK(td_broadcast_send(h1, &action) == 1);
    // FindClass("android/content/Intent") 是本路径唯一一次 FindClass，
    // 其返回值就是 NewObject 的 Intent 类（fake 按 0x1000 + 计数编号）。
    CHECK(g_find_class_count == fc0 + 1);
    CHECK(g_new_object_count == nc0 + 1);
    CHECK(g_new_object_clazz == (void*)(uintptr_t)(0x1000 + fc0));
    CHECK(g_new_object_method == g_intent_ctor_mid);
    // 动作字符串进了 NewStringUTF（本路径唯一一次 NewStringUTF），
    // NewObject 的实参就是该动作 jstr。
    CHECK(strcmp(g_new_string_utf_arg,
                 "android.intent.action.BOOT_COMPLETED") == 0);
    CHECK(g_new_object_arg == FAKE_ACTION_JSTR);
    // getPackageName + setPackage：两次 CallObjectMethod；最后一次是
    // setPackage，实参为包名字符串。
    CHECK(g_call_object_count == oc0 + 2);
    CHECK(g_call_object_method == g_set_package_mid);
    CHECK(g_call_object_arg0 == FAKE_PKG_JSTR);
    // sendBroadcast 在 Activity 上调、实参是刚构造的 Intent。
    CHECK(g_call_void_count == vc0 + 1);
    CHECK(g_call_void_obj == FAKE_ACTIVITY_OBJ);
    CHECK(g_call_void_method == g_send_broadcast_mid);
    CHECK(g_call_void_arg0 == FAKE_NEW_OBJ);
  }

  // td_check_permission: CallIntMethod on the Activity (Context),
  // PERMISSION_GRANTED (0) -> 1, anything else -> 0.
  g_call_int_count = 0;
  g_call_int_ret = 0;
  CHECK(td_check_permission(&perm) == 1);
  CHECK(g_call_int_count == 1);
  CHECK(g_call_int_obj == FAKE_ACTIVITY_OBJ);
  CHECK(g_call_int_method ==
        td_jni_cached_method(TD_JNI_CACHE_CHECK_PERMISSION));
  CHECK(g_call_int_arg == FAKE_PERM_JSTR);
  CHECK(strcmp(g_new_string_utf_arg, "android.permission.CAMERA") == 0);
  g_call_int_ret = -1;
  CHECK(td_check_permission(&perm) == 0);
  // JNI exception -> fail-closed false.
  g_call_int_ret = 0;
  g_exception_pending = 1;
  CHECK(td_check_permission(&perm) == 0);
  CHECK(td_last_jni_error() == 1);

  // td_should_show_rationale: CallBooleanMethod passthrough.
  g_call_boolean_count = 0;
  g_call_boolean_ret = 1;
  CHECK(td_should_show_rationale(&perm) == 1);
  CHECK(g_call_boolean_count == 1);
  g_call_boolean_ret = 0;
  CHECK(td_should_show_rationale(&perm) == 0);

  // td_request_permission, already granted (S2-N15): the event fires
  // synchronously, no dialog is issued, no table entry is made.
  td_event_register(h1, &cls, 5, (void*)handler_record);
  g_call_int_ret = 0;
  g_call_void_count = 0;
  g_h_calls = 0;
  CHECK(td_request_permission(h1, &perm, 5, 42) == 1);
  CHECK(g_h_calls == 1);
  TdString* perm_text = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(perm_text != NULL && perm_text->len == 25 &&
        strcmp(perm_text->data, "android.permission.CAMERA") == 0);
  CHECK(g_h_args[1] == 1 && g_h_args[2] == 0);
  CHECK(g_call_void_count == 0);  // no requestPermissions call
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 42, &lookup_handle,
                          &lookup_event) == 0);

  // td_request_permission, not granted: table entry + requestPermissions
  // (String[] of one + code); the callback then fires and consumes it.
  g_call_int_ret = -1;
  g_call_void_count = 0;
  g_new_object_array_count = 0;
  g_set_object_array_count = 0;
  g_h_calls = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 1);
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 43, &lookup_handle,
                          &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 5);
  CHECK(g_call_void_count == 1);
  CHECK(g_call_void_obj == FAKE_ACTIVITY_OBJ);
  CHECK(g_call_void_method ==
        td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS));
  CHECK(g_call_void_arg0 == FAKE_PERM_ARRAY);
  CHECK(g_call_void_arg1 == 43);
  CHECK(g_new_object_array_count == 1);
  CHECK(g_new_object_array_len == 1);
  CHECK(g_new_object_array_elem_class != NULL &&
        g_new_object_array_elem_class ==
            find_class_ret("java/lang/String"));
  CHECK(g_set_object_array_count == 1);
  CHECK(g_set_object_array_array == FAKE_PERM_ARRAY);
  CHECK(g_set_object_array_index == 0);
  CHECK(g_set_object_array_value == FAKE_PERM_JSTR);
  g_grant_elems[0] = 0;  // PERMISSION_GRANTED
  td_on_permission_result(env, NULL, 0, 43, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[1] == 1 && g_h_args[2] == 0);
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 43, &lookup_handle,
                          &lookup_event) == 0);  // consumed

  // Exception while issuing the request: false, entry dropped.
  g_raise_exception_in_call_void = 1;
  CHECK(td_request_permission(h1, &perm, 5, 44) == 0);
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 44, &lookup_handle,
                          &lookup_event) == 0);
  g_raise_exception_in_call_void = 0;

  // Queue full (S2-N16): false, no dialog, no new entry.
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 500 + i, h1, 5) == 1);
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 45) == 0);
  CHECK(g_call_void_count == 0);
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    td_request_remove(TD_REQUEST_PERMISSION, 500 + i);

  // td_register_receiver (S2-N20): the receiver class is derived from
  // the running Activity's class name; mNativeHandle is written; the
  // instance is held by global ref; IntentFilter(action) +
  // registerReceiver follow. test_forwarders registered a receiver
  // already, so reset the singleton first.
  // D-INT-42: run this under the device-loader model (FindClass fails
  // for app classes). The receiver class must come from the
  // activity's ClassLoader.loadClass with the dotted binary name —
  // never from FindClass, which cannot see app DEX classes on device.
  td_test_reset_receiver();
  void* recv_class_ret = NULL;
  int set_long_before = g_set_long_field_count;
  int call_object_before = g_call_object_count;
  int loadclass_before = g_loadclass_count;
  g_new_object_count = 0;
  g_h_calls = 0;
  g_find_class_fail_app_classes = 1;
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  g_find_class_fail_app_classes = 0;
  CHECK(find_class_call_count("com/example/demo/TieDirectReceiver") == 0);
  CHECK(g_loadclass_count == loadclass_before + 1);
  CHECK(strcmp(g_loadclass_name,
               "com.example.demo.TieDirectReceiver") == 0);
  recv_class_ret = FAKE_RECEIVER_CLASS;
  CHECK(g_new_object_count == 2);
  CHECK(g_new_object_clazzes[0] == recv_class_ret);
  CHECK(g_new_object_clazzes[1] ==
        td_jni_cached_class(TD_JNI_CACHE_INTENT_FILTER_INIT));
  CHECK(g_new_object_methods[1] ==
        td_jni_cached_method(TD_JNI_CACHE_INTENT_FILTER_INIT));
  CHECK(g_new_object_arg == FAKE_ACTION_JSTR);
  CHECK(strcmp(g_new_string_utf_arg,
               "android.intent.action.BOOT_COMPLETED") == 0);
  CHECK(g_set_long_field_count == set_long_before + 1);
  CHECK(g_set_long_field_obj == FAKE_NEW_OBJ);
  CHECK(g_set_long_field_id == FAKE_FIELD_ID);
  CHECK(g_set_long_field_value == (int64_t)(intptr_t)h1);
  CHECK(g_call_object_count > call_object_before);
  CHECK(g_call_object_arg0 ==
        (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000));  // global ref
  // 第 3 段 W6：registerReceiver 拿的是 filter 的全局引用（与
  // receiver 实例同一假值 FAKE_NEW_OBJ + 0x1000，见上行）。
  CHECK(g_call_object_arg1 ==
        (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000));  // IntentFilter
  CHECK(td_receiver_lookup("android.intent.action.BOOT_COMPLETED",
                           &lookup_handle, &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 9);
  // Second registration of the SAME action fails; a DIFFERENT
  // action succeeds (第 3 段 W6 多动作，见 test_receiver_multi_action)。
  CHECK(td_register_receiver(h1, &action, 9) == 0);
  // The registered receiver fires #获得广播.
  td_event_register(h1, &cls, 9, (void*)handler_record);
  td_on_broadcast(env, NULL, 0, FAKE_ACTION_JSTR, FAKE_INTENT);
  CHECK(g_h_calls == 1);
  TdString* action_text = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(action_text != NULL &&
        strcmp(action_text->data,
               "android.intent.action.BOOT_COMPLETED") == 0);
  CHECK(g_h_args[1] == (int64_t)FAKE_INTENT);
}

// td_input_init takes the JavaVM from the activity (D-INT-41).
// The device loads the .so via NativeActivity (android_dlopen_ext),
// so JNI_OnLoad never runs: before the fix, td_jni_env() stayed NULL
// and every JNI builtin silently no-op'd (no permission dialog, no
// TieDirect log line at all). The test drives the device sequence
// with the fake JNI and no JNI_OnLoad call anywhere in the path;
// reverting the fix makes the post-init CHECKs fail.
static void test_input_init_vm(void) {
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  // D-INT-106：末尾的 mNativeHandle 写路径会发布句柄，须恢复现场——
  // 否则残留句柄会劫持后续测试的广播分发（分发优先取当前活动句柄）。
  void* saved_handle = td_activity_handle();
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = NULL;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString perm = make_td_string("android.permission.CAMERA");

  // Activity known, VM unknown (the pre-fix device state): the
  // permission request silently fails, no JNI call is issued.
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() == NULL);
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 0);
  CHECK(g_call_void_count == 0);

  // The activity carries the VM: init fills the JNI cache and the
  // request goes out with the permission and the request code.
  int find_before = g_find_class_count;
  int method_before = g_get_method_count;
  int static_before = g_get_static_method_count;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_find_class_count == find_before + 13);
  // D-INT-45: 13 cache fills (D-75 H1 加 Handler/Looper 3 槽；其中 12 走 GetMethodID，1 走 GetStaticMethodID)
  // + 3 receiver-class resolutions + 5 x 3 template-class resolutions
  // (getName/getClassLoader/loadClass each) + 2 x 2 JS-class loads
  // (getClassLoader/loadClass each, 第 3 段 W6 的 __td_js_methods
  // walk). D-INT-46: the 17 carrier native-method probes moved from
  // GetMethodID to GetStaticMethodID (the carrier natives are
  // static), so they no longer count here; the 33 static probes are
  // the D-75 H1 getMainLooper cache fill plus the 30 carrier probes
  // plus the 2 JS-method probes (第 3 段 W6). GetMethodID is 34 =
  // 12 cache fills + 3 + 15 + 4 (the 13th cache fill is static).
  // D-INT-80: 14 -> 17 carrier probes (5 activity + 1 receiver +
  // 11 template). 第 4 阶段 C13: 17 -> 20 (6 activity + 1 receiver +
  // 13 template). D-INT-104: 20 -> 21 (template 13 -> 14, +
  // nativeOnTtsStop). D-75 H4: 21 -> 22 (activity 6 -> 7, +
  // nativeOnUiResume). D-INT-115: 29 -> 30 (activity 14 -> 15, +
  // 8 debug native)；S4-SF：30 -> 24（activity 15 -> 9，− 7 + 1）；
  // static 探针总数 33 -> 27（1 getMainLooper + 24 carrier + 2 JS）。
  CHECK(g_get_method_count == method_before + 34);
  CHECK(g_get_static_method_count == static_before + 27);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS) != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_CHECK_PERMISSION) != NULL);
  g_call_int_ret = -1;  // not granted -> dialog path
  g_call_void_count = 0;
  g_new_object_array_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 1);
  CHECK(g_call_void_count == 1);
  CHECK(g_call_void_obj == FAKE_ACTIVITY_OBJ);
  CHECK(g_call_void_method ==
        td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS));
  CHECK(g_call_void_arg0 == FAKE_PERM_ARRAY);
  CHECK(g_call_void_arg1 == 43);
  CHECK(g_new_object_array_count == 1);
  CHECK(g_new_object_array_len == 1);
  CHECK(strcmp(g_new_string_utf_arg, "android.permission.CAMERA") == 0);
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;
  CHECK(td_request_lookup(TD_REQUEST_PERMISSION, 43, &lookup_handle,
                          &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 5);

  // Second init is idempotent (no second cache fill).
  int find_after = g_find_class_count;
  td_input_init(&g_fake_activity);
  CHECK(g_find_class_count == find_after);

  // The mNativeHandle write path also comes alive (it early-returned
  // on NULL env before the fix).
  g_set_long_field_count = 0;
  g_set_long_field_obj = NULL;
  g_set_long_field_id = NULL;
  g_set_long_field_value = 0;
  td_set_activity_handle(h1);
  CHECK(g_set_long_field_count == 1);
  CHECK(g_set_long_field_obj == FAKE_ACTIVITY_OBJ);
  CHECK(g_set_long_field_id == FAKE_FIELD_ID);
  CHECK(g_set_long_field_value == (int64_t)(intptr_t)h1);

  // Clean up the pending entry so later tests start fresh.
  td_request_remove(TD_REQUEST_PERMISSION, 43);
  td_set_activity_handle(saved_handle);  // D-INT-106：恢复现场
}

// D-INT-42: the full device sequence under the device-loader model.
// FindClass fails for app classes (the boot loader cannot see app
// DEX, D-INT-28); the receiver class must still resolve through the
// activity's ClassLoader.loadClass, and the permission request must
// still reach requestPermissions. Reverting the receiver fix makes
// the registration CHECK fail (the old FindClass returns NULL and
// the exception is pending).
static void test_device_loader_receiver_and_request(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  TdString perm = make_td_string("android.permission.CAMERA");
  TdString action = make_td_string("com.example.demo.PING");
  int describe_before = g_exception_describe_count;

  // Device sequence: activity init fills the framework-only cache
  // (all thirteen FindClass calls are framework classes, so they
  // resolve even under the device loader).
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS) != NULL);

  // Receiver registration goes through the activity's ClassLoader,
  // never through FindClass for the app class.
  int loadclass_before = g_loadclass_count;
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  CHECK(g_loadclass_count == loadclass_before + 1);
  CHECK(strcmp(g_loadclass_name,
               "com.example.demo.TieDirectReceiver") == 0);
  CHECK(find_class_call_count("com/example/demo/TieDirectReceiver") == 0);
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 9);

  // Permission request still goes out (framework cache path only).
  td_event_register(h1, &cls, 5, (void*)handler_record);
  g_call_int_ret = -1;  // not granted -> dialog path
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 1);
  CHECK(g_call_void_count == 1);
  CHECK(g_call_void_method ==
        td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS));
  CHECK(g_call_void_arg1 == 43);
  td_request_remove(TD_REQUEST_PERMISSION, 43);

  // No JNI failure was described anywhere in this sequence: every
  // step succeeded, so no exception text should have been printed.
  CHECK(g_exception_describe_count == describe_before);

  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
}

// D-INT-44: the JNIEnv* table lookup needs the same one dereference
// as the JavaVM* (D-INT-43). A JNIEnv* value is the address of the
// thread's JNIEnvExt object, whose first field is the table pointer;
// the old macro indexed the table straight off env, so on device the
// first FindClass call read JNIEnvExt+48 (a heap pointer) and jumped
// into non-executable memory (SIGSEGV at td_jni_init_cache+108, 11th
// device log). The fake env is g_fake_jni_env_obj, modelled exactly
// like the real ABI ([0] = table, [1..199] = NULL sentinels), so
// reverting the dereference makes this test fail: the old indexing
// reads NULL sentinels, FindClass returns NULL, and the request
// never goes out (the cache-init path would panic instead). Runs
// after test_forwarders: it refills the cache, and the fake mints
// fresh method ids (0x3000 + counter) on every fill; the getData /
// toString branches match the current cached ids (D-INT-46), so a
// refill before test_forwarders no longer breaks the activity-result
// sub-test.
static void test_jni_env_deref(void) {
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString perm = make_td_string("android.permission.CAMERA");

  // Device path: activity init fills the framework cache through the
  // dereferenced env, then the permission request reaches
  // requestPermissions with the permission and the request code.
  int find_before = g_find_class_count;
  int method_before = g_get_method_count;
  int static_before = g_get_static_method_count;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_find_class_count == find_before + 13);
  // D-INT-45: 13 cache fills (D-75 H1 加 Handler/Looper 3 槽；其中 12 走 GetMethodID，1 走 GetStaticMethodID)
  // + 3 receiver-class resolutions + 5 x 3 template-class resolutions
  // (getName/getClassLoader/loadClass each) + 2 x 2 JS-class loads
  // (getClassLoader/loadClass each, 第 3 段 W6 的 __td_js_methods
  // walk). D-INT-46: the 17 carrier native-method probes moved from
  // GetMethodID to GetStaticMethodID (the carrier natives are
  // static), so they no longer count here; the 33 static probes are
  // the D-75 H1 getMainLooper cache fill plus the 30 carrier probes
  // plus the 2 JS-method probes (第 3 段 W6). GetMethodID is 34 =
  // 12 cache fills + 3 + 15 + 4 (the 13th cache fill is static).
  // D-INT-80: 14 -> 17 carrier probes (5 activity + 1 receiver +
  // 11 template). 第 4 阶段 C13: 17 -> 20 (6 activity + 1 receiver +
  // 13 template). D-INT-104: 20 -> 21 (template 13 -> 14, +
  // nativeOnTtsStop). D-75 H4: 21 -> 22 (activity 6 -> 7, +
  // nativeOnUiResume). D-INT-115: 29 -> 30 (activity 14 -> 15, +
  // 8 debug native)；S4-SF：30 -> 24（activity 15 -> 9，− 7 + 1）；
  // static 探针总数 33 -> 27（1 getMainLooper + 24 carrier + 2 JS）。
  CHECK(g_get_method_count == method_before + 34);
  CHECK(g_get_static_method_count == static_before + 27);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS) != NULL);
  g_call_int_ret = -1;  // not granted -> dialog path
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 1);
  CHECK(g_call_void_count == 1);
  CHECK(g_call_void_method ==
        td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS));
  CHECK(g_call_void_arg1 == 43);
  td_request_remove(TD_REQUEST_PERMISSION, 43);

  // VM table pointer NULL: td_jni_env() returns NULL, the request
  // fails without any JNI call, no crash.
  td_test_reset_jni();
  g_vm_obj = NULL;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_jni_env() == NULL);
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 0);
  CHECK(g_call_void_count == 0);
  g_vm_obj = g_vm_table;

  // Env table pointer NULL: the env object is still handed out, but
  // every table lookup returns NULL, so the request fails cleanly
  // (no indirect call through a NULL/garbage slot, no crash).
  td_test_reset_jni();
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_jni_env() != NULL);
  g_fake_jni_env_obj[0] = NULL;
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 0);
  CHECK(g_call_void_count == 0);
  g_fake_jni_env_obj[0] = g_env_table;

  // Leave the state exactly as test_jni_cache left it (cache filled,
  // VM saved) so the tests after this one see the same world.
  td_test_reset_jni();
  setup_fake_jni();
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS) != NULL);
}

// D-INT-43: JNIEnv acquisition on a detached thread, and the real
// JavaVM* shape. The fake JavaVM* is &g_vm_obj (a pointer to the
// table pointer, exactly like the NDK ABI); the old code indexed the
// table straight off the JavaVM* and read garbage past the JavaVM
// object, so GetEnv and AttachCurrentThread both "failed" on device
// even on the main thread (10th device log: TID == PID, yet
// "no JNIEnv" on every path). Reverting the runtime dereference
// makes this test fail: with the real-ABI fake, the old indexing
// reads past g_vm_obj into zeroed statics, so no env is ever
// returned (and test_jni_cache fails the same way).
static void test_jni_env_attach(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString perm = make_td_string("android.permission.CAMERA");

  // Detached thread: GetEnv reports JNI_EDETACHED, attach succeeds.
  // The env comes from AttachCurrentThread with JavaVMAttachArgs
  // {1.6, "TieDirect", NULL}; the cache then fills and the request
  // goes out.
  g_get_env_count = 0;
  g_attach_count = 0;
  g_jni_detach_count = 0;
  g_get_env_ret = -2;  // JNI_EDETACHED
  g_attach_ret = 0;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_get_env_count == 1);
  CHECK(g_attach_count == 1);
  CHECK(g_attach_args != NULL);
  CHECK(g_attach_args_version == 0x00010006);
  CHECK(g_attach_args_name != NULL &&
        strcmp(g_attach_args_name, "TieDirect") == 0);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_REQUEST_PERMISSIONS) != NULL);
  g_call_int_ret = -1;  // not granted -> dialog path
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 1);
  CHECK(g_call_void_count == 1);
  CHECK(g_call_void_arg1 == 43);
  td_request_remove(TD_REQUEST_PERMISSION, 43);

  // Detach: only a thread attached here is detached, and the cached
  // env is forgotten, so the next td_jni_env re-attaches.
  td_jni_detach_current_thread();
  CHECK(g_jni_detach_count == 1);
  CHECK(td_jni_env() != NULL);
  CHECK(g_attach_count == 2);
  CHECK(g_get_env_count == 2);

  // Attach failure: no env, the request fails without any JNI call.
  // D-INT-45: td_input_init now acquires the env twice here -- once
  // for the cache fill, once for the native registration -- and
  // nothing is cached in this state, so each attempt retries GetEnv
  // and Attach. 第 3 段 W6 adds two more acquisitions (the JS-method
  // walk calls td_register_natives_for_class once per table entry,
  // two entries here): 4 + 4 after init, 5 after the extra
  // td_jni_env below.
  td_test_reset_jni();
  g_get_env_count = 0;
  g_attach_count = 0;
  g_jni_detach_count = 0;
  g_get_env_ret = -2;
  g_attach_ret = -1;
  td_input_init(&g_fake_activity);
  CHECK(g_get_env_count == 4);
  CHECK(g_attach_count == 4);
  CHECK(td_jni_env() == NULL);
  CHECK(g_attach_count == 5);
  g_call_void_count = 0;
  CHECK(td_request_permission(h1, &perm, 5, 43) == 0);
  CHECK(g_call_void_count == 0);

  // Main thread: GetEnv succeeds, attach is never called, detach is
  // a no-op (the main thread must never be detached).
  td_test_reset_jni();
  g_get_env_count = 0;
  g_attach_count = 0;
  g_jni_detach_count = 0;
  g_get_env_ret = 0;
  g_attach_ret = 0;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_get_env_count == 1);
  CHECK(g_attach_count == 0);
  td_jni_detach_current_thread();
  CHECK(g_jni_detach_count == 0);
}

// D-INT-45: carrier native registration. Runs after
// test_jni_env_attach (it refills the cache and the fake mints fresh
// method ids, so nothing after it may depend on specific ids) and
// before test_request_table (which uses no JNI). The device sequence:
// td_input_init registers the three DEX native methods with
// RegisterNatives, because ART's by-name lookup cannot see the .so's
// Java_* symbols (android_dlopen_ext load path, no System.loadLibrary
// -- twelfth retest: UnsatisfiedLinkError on nativeOnPermissionResult
// after the dialog was answered).
static void test_register_carrier_natives(void) {
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;
  TdString cls = make_class_name("示例.应用.主窗口");

  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  g_register_natives_ret = 0;
  g_get_method_id_null_count = 0;
  g_loadclass_fail = 0;
  g_register_natives_count = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;

  // (1) Before registration, ART's by-name lookup finds nothing: the
  // device failure, modelled. The symbols exist in the .so, but the
  // lookup path cannot see them.
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnPermissionResult",
                         "(JI[Ljava/lang/String;[I)V") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnActivityResult",
                         "(JIILandroid/content/Intent;)V") == NULL);
  CHECK(fake_art_resolve(FAKE_RECEIVER_CLASS, "nativeOnBroadcast",
                         "(JLjava/lang/String;Landroid/content/Intent;)V") == NULL);

  // (2) The device sequence: td_input_init registers all twenty-six
  // carrier natives, with the exact DEX names/signatures and the C
  // function pointers, plus the two JS methods from the
  // __td_js_methods table (第 3 段 W6) -- twenty-three in all -- and
  // nothing else (no FindClass beyond the 13 cache slots: the
  // registration path uses GetObjectClass only).
  int reg_before = g_register_natives_count;
  int find_before = g_find_class_count;
  int static_before = g_get_static_method_count;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_register_natives_count == reg_before + 26);  // D-INT-115: 31 -> 32 (+1 dispatch 探针）；S4-SF：32 -> 26（− 7 旧 debug native + 1 nativeOnDebugLog）
  CHECK(g_find_class_count == find_before + 13);
  // Activity natives, in table order.
  CHECK(g_reg_native_clazz[reg_before + 0] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 0],
               "nativeOnPermissionResult") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 0],
               "(JI[Ljava/lang/String;[I)V") == 0);
  CHECK(g_reg_native_fns[reg_before + 0] ==
        (void*)td_on_permission_result);
  CHECK(g_reg_native_clazz[reg_before + 1] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 1],
               "nativeOnActivityResult") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 1],
               "(JIILandroid/content/Intent;)V") == 0);
  CHECK(g_reg_native_fns[reg_before + 1] == (void*)td_on_activity_result);
  // D-INT-80: the Activity-carrier destroy + input natives.
  CHECK(g_reg_native_clazz[reg_before + 2] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 2], "nativeOnDestroy") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 2],
               "(Landroid/app/Activity;)V") == 0);
  CHECK(g_reg_native_fns[reg_before + 2] == (void*)td_activity_destroy);
  CHECK(g_reg_native_clazz[reg_before + 3] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 3],
               "nativeOnTouchEvent") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 3],
               "(JLandroid/view/MotionEvent;)Z") == 0);
  CHECK(g_reg_native_fns[reg_before + 3] == (void*)td_on_touch_event);
  CHECK(g_reg_native_clazz[reg_before + 4] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 4], "nativeOnKeyEvent") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 4],
               "(JLandroid/view/KeyEvent;)Z") == 0);
  CHECK(g_reg_native_fns[reg_before + 4] == (void*)td_on_key_event);
  // 第 4 阶段 C13：Activity 份的任务事件通用转发（表末）。
  CHECK(g_reg_native_clazz[reg_before + 5] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 5], "nativeOnTaskEvent") ==
        0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 5], "(JIJ)V") == 0);
  CHECK(g_reg_native_fns[reg_before + 5] == (void*)td_on_task_event);
  // D-75 H4：Activity 份的 UI 恢复唤醒 tick（表末，C13 之后）。
  CHECK(g_reg_native_clazz[reg_before + 6] == FAKE_ACTIVITY_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 6], "nativeOnUiResume") ==
        0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 6], "()V") == 0);
  CHECK(g_reg_native_fns[reg_before + 6] == (void*)td_on_ui_resume);
  // S4-SF：只剩 1 个 debug native（nativeOnDebugLog，表内 UiResume
  // 之后、Receiver 之前）+ dispatch 探针。
  static const struct {
    const char* name;
    const char* sig;
    void* fn;
  } kDebugNatives[] = {
      {"nativeOnDebugLog", "(Ljava/lang/String;)V",
       (void*)td_on_debug_log},
      {"nativeOnDebugDispatchProbe",
       "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V",
       (void*)td_on_debug_dispatch_probe},
  };
  for (size_t i = 0;
       i < sizeof(kDebugNatives) / sizeof(kDebugNatives[0]); ++i) {
    int k = reg_before + 7 + (int)i;
    CHECK(g_reg_native_clazz[k] == FAKE_ACTIVITY_CLASS);
    CHECK(strcmp(g_reg_native_names[k], kDebugNatives[i].name) == 0);
    CHECK(strcmp(g_reg_native_sigs[k], kDebugNatives[i].sig) == 0);
    CHECK(g_reg_native_fns[k] == kDebugNatives[i].fn);
  }
  // Receiver native, resolved through the activity's class loader.
  CHECK(g_reg_native_clazz[reg_before + 9] == FAKE_RECEIVER_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 9], "nativeOnBroadcast") ==
        0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 9],
               "(JLjava/lang/String;Landroid/content/Intent;)V") == 0);
  CHECK(g_reg_native_fns[reg_before + 9] == (void*)td_on_broadcast);
  // Stage-3 W5: the five template carrier classes, in registration
  // order (WebViewClient, WebChromeClient, TTS init, TTS progress,
  // overlay). This table is the sync check of design §4.4: it must
  // match carrier_templates.cpp's kTemplateClasses row for row --
  // name, signature and C forwarder -- or the check below fails.
  static const struct {
    void* clazz;
    const char* name;
    const char* sig;
    void* fn;
  } kTemplateNatives[] = {
      {FAKE_WEBVIEW_CLIENT_CLASS, "nativeOnPageFinished",
       "(JLandroid/webkit/WebView;Ljava/lang/String;)V",
       (void*)td_on_page_finished},
      {FAKE_WEBVIEW_CLIENT_CLASS, "nativeOnReceivedError",
       "(JLandroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V",
       (void*)td_on_received_error},
      {FAKE_WEBVIEW_CLIENT_CLASS, "nativeShouldOverrideUrlLoading",
       "(JLandroid/webkit/WebView;Ljava/lang/String;)Z",
       (void*)td_on_should_override_url_loading},
      {FAKE_WEBCHROME_CLIENT_CLASS, "nativeOnProgressChanged",
       "(JLandroid/webkit/WebView;I)V", (void*)td_on_progress_changed},
      {FAKE_WEBCHROME_CLIENT_CLASS, "nativeOnJsAlert",
       "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
       "Landroid/webkit/JsResult;)Z",
       (void*)td_on_js_alert},
      {FAKE_WEBCHROME_CLIENT_CLASS, "nativeOnJsConfirm",
       "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
       "Landroid/webkit/JsResult;)Z",
       (void*)td_on_js_confirm},
      {FAKE_TTS_INIT_CLASS, "nativeOnTtsInit", "(JI)V",
       (void*)td_on_tts_init},
      // 第 4 阶段 C13：TTS-init 份的任务事件通用转发（表内相邻）。
      {FAKE_TTS_INIT_CLASS, "nativeOnTaskEvent", "(JIJ)V",
       (void*)td_on_task_event},
      {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsStart",
       "(JLjava/lang/String;)V", (void*)td_on_tts_start},
      {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsDone",
       "(JLjava/lang/String;)V", (void*)td_on_tts_done},
      {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsError",
       "(JLjava/lang/String;)V", (void*)td_on_tts_error},
      // D-INT-104：话语被停止（onStop；表内相邻，同 td_runtime.c）。
      {FAKE_TTS_PROGRESS_CLASS, "nativeOnTtsStop",
       "(JLjava/lang/String;Z)V", (void*)td_on_tts_stop},
      // 第 4 阶段 C13：TTS-progress 份的任务事件通用转发（表内相邻）。
      {FAKE_TTS_PROGRESS_CLASS, "nativeOnTaskEvent", "(JIJ)V",
       (void*)td_on_task_event},
      {FAKE_OVERLAY_CLASS, "nativeOnOverlayTouch",
       "(JLandroid/view/View;Landroid/view/MotionEvent;)Z",
       (void*)td_on_overlay_touch},
  };
  for (size_t i = 0;
       i < sizeof(kTemplateNatives) / sizeof(kTemplateNatives[0]); ++i) {
    int k = reg_before + 10 + (int)i;  // D-INT-80: 5 activity + 1 receiver
                                       // （第 4 阶段 C13：activity 6 个；
                                       // D-75 H4：activity 7 个；
                                       // S4-DBG：activity 14 个 + receiver；
                                       // D-INT-115：activity 15 个 + receiver；
                                       // S4-SF：activity 9 个 + receiver）
    CHECK(g_reg_native_clazz[k] == kTemplateNatives[i].clazz);
    CHECK(strcmp(g_reg_native_names[k], kTemplateNatives[i].name) == 0);
    CHECK(strcmp(g_reg_native_sigs[k], kTemplateNatives[i].sig) == 0);
    CHECK(g_reg_native_fns[k] == kTemplateNatives[i].fn);
  }
  CHECK(g_loadclass_count >= 6);
  CHECK(loadclass_saw("com.example.demo.TieDirectReceiver"));
  CHECK(loadclass_saw("com.example.demo.TieDirectWebViewClient"));
  CHECK(loadclass_saw("com.example.demo.TieDirectWebChromeClient"));
  CHECK(loadclass_saw("com.example.demo.TieDirectTtsInitListener"));
  CHECK(loadclass_saw("com.example.demo.TieDirectTtsProgressListener"));
  CHECK(loadclass_saw("com.example.demo.TieDirectOverlayListener"));
  // 第 3 段 W6：the __td_js_methods walk runs after the carrier
  // registration, so the last loadClass is the JS class, not the
  // overlay listener.
  CHECK(strcmp(g_loadclass_name, "com.example.demo.JsBridge") == 0);

  // (3) After registration, ART resolves all twenty-six to the C functions.
  // S4-SF：只剩 1 个 debug native（nativeOnDebugLog）解析到新增的
  // C 入口；7 个旧名解析不到（未注册）。
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugLog",
                         "(Ljava/lang/String;)V") == (void*)td_on_debug_log);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugSetup",
                         "(JFII)V") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugSurfaceCreated",
                         "(JILandroid/view/Surface;)V") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugSurfaceChanged",
                         "(JIII)V") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugSurfaceDestroyed",
                         "(JI)V") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugFrame",
                         "(JII)V") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugToggle",
                         "(J)Z") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugIsExpanded",
                         "(J)Z") == NULL);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDebugDispatchProbe",
                         "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V") ==
        (void*)td_on_debug_dispatch_probe);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnPermissionResult",
                         "(JI[Ljava/lang/String;[I)V") ==
        (void*)td_on_permission_result);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnActivityResult",
                         "(JIILandroid/content/Intent;)V") ==
        (void*)td_on_activity_result);
  // 第 4 阶段 C13：三份 nativeOnTaskEvent 各自解析到同一 C 实现。
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnTaskEvent",
                         "(JIJ)V") == (void*)td_on_task_event);
  CHECK(fake_art_resolve(FAKE_TTS_INIT_CLASS, "nativeOnTaskEvent",
                         "(JIJ)V") == (void*)td_on_task_event);
  CHECK(fake_art_resolve(FAKE_TTS_PROGRESS_CLASS, "nativeOnTaskEvent",
                         "(JIJ)V") == (void*)td_on_task_event);
  // D-75 H4：nativeOnUiResume 解析到 tick 入口 td_on_ui_resume。
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnUiResume",
                         "()V") == (void*)td_on_ui_resume);
  // D-INT-80: the three new carrier natives resolve too.
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnDestroy",
                         "(Landroid/app/Activity;)V") ==
        (void*)td_activity_destroy);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnTouchEvent",
                         "(JLandroid/view/MotionEvent;)Z") ==
        (void*)td_on_touch_event);
  CHECK(fake_art_resolve(FAKE_ACTIVITY_CLASS, "nativeOnKeyEvent",
                         "(JLandroid/view/KeyEvent;)Z") ==
        (void*)td_on_key_event);
  CHECK(fake_art_resolve(FAKE_RECEIVER_CLASS, "nativeOnBroadcast",
                         "(JLjava/lang/String;Landroid/content/Intent;)V") == (void*)td_on_broadcast);
  for (size_t i = 0;
       i < sizeof(kTemplateNatives) / sizeof(kTemplateNatives[0]); ++i) {
    CHECK(fake_art_resolve(kTemplateNatives[i].clazz,
                           kTemplateNatives[i].name,
                           kTemplateNatives[i].sig) ==
          kTemplateNatives[i].fn);
  }

  // (4) Dispatch through the resolved pointer reaches the C
  // implementation: a granted permission result fires the handler
  // with (perm text, granted=1, permanent=0).
  typedef void (*PermResultFn)(void*, void*, int64_t, int32_t, void*,
                               void*);
  PermResultFn perm_fn = (PermResultFn)fake_art_resolve(
      FAKE_ACTIVITY_CLASS, "nativeOnPermissionResult",
      "(JI[Ljava/lang/String;[I)V");
  CHECK(perm_fn != NULL);
  td_event_register(h1, &cls, 5, (void*)handler_record);
  CHECK(td_request_register(TD_REQUEST_PERMISSION, 7, h1, 5) == 1);
  g_grant_elems[0] = 0;  // PERMISSION_GRANTED
  g_h_calls = 0;
  if (perm_fn != NULL) {
    perm_fn(env, FAKE_ACTIVITY_CLASS, 0, 7, FAKE_CLASS_OBJ, FAKE_CLASS_OBJ);
    CHECK(g_h_calls == 1);
    CHECK(g_h_args[1] == 1);
    CHECK(g_h_args[2] == 0);
  }

  // (4b) D-INT-46: the Java callback path end to end -- dispatch the
  // other two natives through the resolved pointers too, not just
  // nativeOnPermissionResult. The 14th retest proved registration
  // alone is not enough: the callback path must actually reach the C
  // implementation (the 13th retest's "V4 pass" was only the
  // already-granted fast path, which never touches the Java callback).
  // Broadcast: fire (handle, event 9) with the action text, and the
  // Intent in the second slot (第 3 段 W6：Extras 入事件包末槽）。
  CHECK(td_receiver_register(h1, 9,
                             "android.intent.action.BOOT_COMPLETED") == 1);
  td_event_register(h1, &cls, 9, (void*)handler_record);
  typedef void (*BroadcastFn)(void*, void*, int64_t, void*, void*);
  BroadcastFn bc_fn = (BroadcastFn)fake_art_resolve(
      FAKE_RECEIVER_CLASS, "nativeOnBroadcast", "(JLjava/lang/String;Landroid/content/Intent;)V");
  CHECK(bc_fn != NULL);
  g_h_calls = 0;
  if (bc_fn != NULL) {
    bc_fn(env, FAKE_RECEIVER_CLASS, 0, FAKE_ACTION_JSTR, FAKE_INTENT);
    CHECK(g_h_calls == 1);
    TdString* bc_text = (TdString*)(uintptr_t)g_h_args[0];
    CHECK(bc_text != NULL && bc_text->data != NULL &&
          strcmp(bc_text->data,
                 "android.intent.action.BOOT_COMPLETED") == 0);
    CHECK(g_h_args[1] == (int64_t)FAKE_INTENT);
  }
  // Activity result: fire (handle, event 6) with
  // (request_code, result_code, data text from getData/toString,
  // Intent in the fourth slot).
  td_event_register(h1, &cls, 6, (void*)handler_record);
  CHECK(td_request_register(TD_REQUEST_ACTIVITY_RESULT, 3, h1, 6) == 1);
  typedef void (*ActivityResultFn)(void*, void*, int64_t, int32_t, int32_t,
                                   void*);
  ActivityResultFn ar_fn = (ActivityResultFn)fake_art_resolve(
      FAKE_ACTIVITY_CLASS, "nativeOnActivityResult",
      "(JIILandroid/content/Intent;)V");
  CHECK(ar_fn != NULL);
  g_h_calls = 0;
  if (ar_fn != NULL) {
    ar_fn(env, FAKE_ACTIVITY_CLASS, 0, 3, -1, FAKE_INTENT);
    CHECK(g_h_calls == 1);
    CHECK(g_h_args[0] == 3);
    CHECK(g_h_args[1] == -1);
    TdString* ar_text = (TdString*)(uintptr_t)g_h_args[2];
    CHECK(ar_text != NULL && ar_text->data != NULL &&
          strcmp(ar_text->data, "content://x/y") == 0);
    CHECK(g_h_args[3] == (int64_t)FAKE_INTENT);  // 第 3 段 W6：Intent 末槽
  }
  td_test_reset_receiver();

  // (5) A second init is idempotent: no further registrations
  // (the carrier once-guard and the JS once-guard, 第 3 段 W6).
  td_input_init(&g_fake_activity);
  CHECK(g_register_natives_count == reg_before + 26);  // D-INT-115: 31 -> 32 (+1 dispatch 探针）；S4-SF：32 -> 26

  // (6) Registration failure is loud: RegisterNatives returns -1, the
  // warn line is logged (asserted in main), and the failed pass binds
  // no method -- scoped to this pass, since the earlier successful
  // registrations stay in the table (ART never unregisters).
  td_test_reset_jni();
  g_register_natives_ret = -1;
  int reg_fail_before = g_register_natives_count;
  td_input_init(&g_fake_activity);
  CHECK(g_register_natives_count == reg_fail_before);
  CHECK(find_reg_entry(FAKE_ACTIVITY_CLASS, "nativeOnPermissionResult",
                       "(JI[Ljava/lang/String;[I)V", reg_fail_before) == -1);
  g_register_natives_ret = 0;

  // (7) Greeting-like app: the carrier declares none of the native
  // methods, so all thirty are skipped and nothing is registered;
  // the probe misses are expected, not JNI errors. The two JS
  // methods are in the null list too (第 3 段 W6): the app declares
  // no JS interface either, so the __td_js_methods walk binds nothing.
  td_test_reset_jni();
  td_set_last_jni_error(0);
  static const char* kAllNatives[] = {
      "nativeOnPermissionResult", "nativeOnActivityResult",
      "nativeOnDestroy", "nativeOnTouchEvent", "nativeOnKeyEvent",
      "nativeOnTaskEvent", "nativeOnUiResume",
      // S4-SF: 2 个 debug native（nativeOnDebugLog + dispatch 探针；
      // carrier-less 应用一个都不声明）。
      "nativeOnDebugLog", "nativeOnDebugDispatchProbe",
      "nativeOnBroadcast",
      "nativeOnPageFinished",
      "nativeOnReceivedError", "nativeShouldOverrideUrlLoading",
      "nativeOnProgressChanged", "nativeOnJsAlert", "nativeOnJsConfirm",
      "nativeOnTtsInit", "nativeOnTtsStart", "nativeOnTtsDone",
      "nativeOnTtsError", "nativeOnTtsStop", "nativeOnOverlayTouch",
      "nativeJs_greet",
      "nativeJs_add"};
  for (size_t i = 0; i < sizeof(kAllNatives) / sizeof(kAllNatives[0]); ++i)
    g_get_method_id_null_names[i] = kAllNatives[i];
  g_get_method_id_null_count = 24;  // D-INT-115: 29 -> 30 (+1 dispatch 探针）；S4-SF：30 -> 24（− 7 旧 debug native + 1 nativeOnDebugLog）
  int reg_skip_before = g_register_natives_count;
  td_input_init(&g_fake_activity);
  CHECK(g_register_natives_count == reg_skip_before);
  CHECK(td_last_jni_error() == 0);
  g_get_method_id_null_count = 0;

  // (8) No receiver class in the DEX: loadClass fails, the broadcast
  // native is skipped, but the fifteen activity natives still register.
  // (D-INT-115: fourteen -> fifteen，+1 dispatch 探针。)
  // Scoped to this pass: the broadcast entry from (2) stays in the
  // table, so only the absence of a NEW broadcast entry proves the
  // skip. The receiver miss itself is quiet (D-INT-45); the JS
  // table's class load fails loudly (第 3 段 W6) -- the table
  // promises the class exists, so a load failure is a real error
  // and sets the sticky flag (reset below).
  td_test_reset_jni();
  td_set_last_jni_error(0);
  g_loadclass_fail = 1;
  int reg_norecv_before = g_register_natives_count;
  td_input_init(&g_fake_activity);
  CHECK(g_register_natives_count == reg_norecv_before + 9);  // S4-SF：15 -> 9（7 base + 2 debug）
  CHECK(find_reg_entry(FAKE_ACTIVITY_CLASS, "nativeOnPermissionResult",
                       "(JI[Ljava/lang/String;[I)V", reg_norecv_before) >=
        0);
  CHECK(find_reg_entry(FAKE_RECEIVER_CLASS, "nativeOnBroadcast",
                       "(JLjava/lang/String;Landroid/content/Intent;)V", reg_norecv_before) == -1);
  CHECK(td_last_jni_error() == 1);  // JS-class load failed, loud
  td_set_last_jni_error(0);
  g_loadclass_fail = 0;
  g_find_class_fail_app_classes = 0;

  // (9) D-INT-46: the fake models ART's static/instance split, so the
  // old probe fails here and the new one succeeds. Reverting the
  // runtime probe to GetMethodID makes (2) fail: the fake's
  // GetMethodID returns NULL for the static natives, exactly like
  // NoSuchMethodError on device.
  // (9a) GetMethodID on a static native returns NULL with a pending
  // exception -- the old probe's exact failure (13th/14th logs).
  g_exception_pending = 0;
  CHECK(fake_get_method_id(env, FAKE_ACTIVITY_CLASS,
                           "nativeOnPermissionResult",
                           "(JI[Ljava/lang/String;[I)V") == NULL);
  CHECK(g_exception_pending == 1);
  g_exception_pending = 0;
  // (9b) GetStaticMethodID on the wrong class fails too: the
  // broadcast native lives on the receiver class, not the activity.
  CHECK(fake_get_static_method_id(env, FAKE_ACTIVITY_CLASS,
                                  "nativeOnBroadcast",
                                  "(JLjava/lang/String;Landroid/content/Intent;)V") == NULL);
  CHECK(g_exception_pending == 1);
  g_exception_pending = 0;
  // (9c) ... and on the right class it resolves.
  CHECK(fake_get_static_method_id(env, FAKE_RECEIVER_CLASS,
                                  "nativeOnBroadcast",
                                  "(JLjava/lang/String;Landroid/content/Intent;)V") != NULL);
  // (9d) The (2) pass's probes went through GetStaticMethodID, on
  // the right classes, with the exact DEX names/signatures.
  // D-75 H1: the first static probe of the pass is the cache fill's
  // Looper.getMainLooper (slot 12) — the carrier probes follow it,
  // shifted by one (static_before+1..8). Its clazz is the Looper
  // class resolved in the same pass (FindClass return + NewGlobalRef
  // 0x1000), not the CURRENT cached class: §3-§8 re-init the cache
  // in this test and each refill re-mints the fake class pointers.
  CHECK(g_get_static_method_count >= static_before + 29);  // S4-DBG: 22 -> 29 (+7 缎带 native 探针)
  CHECK(g_get_static_method_clazzes[static_before + 0] ==
        (void*)((uintptr_t)find_class_ret("android/os/Looper") +
                0x1000));
  CHECK(g_get_static_method_names[static_before + 0] != NULL &&
        strcmp(g_get_static_method_names[static_before + 0],
               "getMainLooper") == 0);
  CHECK(g_get_static_method_sigs[static_before + 0] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 0],
               "()Landroid/os/Looper;") == 0);
  CHECK(g_get_static_method_rets[static_before + 0] != NULL);
  CHECK(g_get_static_method_clazzes[static_before + 1] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 1] != NULL &&
        strcmp(g_get_static_method_names[static_before + 1],
               "nativeOnPermissionResult") == 0);
  CHECK(g_get_static_method_sigs[static_before + 1] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 1],
               "(JI[Ljava/lang/String;[I)V") == 0);
  CHECK(g_get_static_method_rets[static_before + 1] != NULL);
  CHECK(g_get_static_method_clazzes[static_before + 2] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 2] != NULL &&
        strcmp(g_get_static_method_names[static_before + 2],
               "nativeOnActivityResult") == 0);
  CHECK(g_get_static_method_sigs[static_before + 2] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 2],
               "(JIILandroid/content/Intent;)V") == 0);
  CHECK(g_get_static_method_rets[static_before + 2] != NULL);
  // D-INT-80: the three new carrier natives are probed next, in
  // table order, on the activity class.
  CHECK(g_get_static_method_clazzes[static_before + 3] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 3] != NULL &&
        strcmp(g_get_static_method_names[static_before + 3],
               "nativeOnDestroy") == 0);
  CHECK(g_get_static_method_sigs[static_before + 3] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 3],
               "(Landroid/app/Activity;)V") == 0);
  CHECK(g_get_static_method_rets[static_before + 3] != NULL);
  CHECK(g_get_static_method_clazzes[static_before + 4] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 4] != NULL &&
        strcmp(g_get_static_method_names[static_before + 4],
               "nativeOnTouchEvent") == 0);
  CHECK(g_get_static_method_sigs[static_before + 4] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 4],
               "(JLandroid/view/MotionEvent;)Z") == 0);
  CHECK(g_get_static_method_rets[static_before + 4] != NULL);
  CHECK(g_get_static_method_clazzes[static_before + 5] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 5] != NULL &&
        strcmp(g_get_static_method_names[static_before + 5],
               "nativeOnKeyEvent") == 0);
  CHECK(g_get_static_method_sigs[static_before + 5] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 5],
               "(JLandroid/view/KeyEvent;)Z") == 0);
  CHECK(g_get_static_method_rets[static_before + 5] != NULL);
  // 第 4 阶段 C13：Activity 份的 nativeOnTaskEvent 探针（表末）。
  CHECK(g_get_static_method_clazzes[static_before + 6] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 6] != NULL &&
        strcmp(g_get_static_method_names[static_before + 6],
               "nativeOnTaskEvent") == 0);
  CHECK(g_get_static_method_sigs[static_before + 6] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 6],
               "(JIJ)V") == 0);
  CHECK(g_get_static_method_rets[static_before + 6] != NULL);
  // D-75 H4：Activity 份的 nativeOnUiResume 探针（表末，C13 之后）。
  CHECK(g_get_static_method_clazzes[static_before + 7] ==
        FAKE_ACTIVITY_CLASS);
  CHECK(g_get_static_method_names[static_before + 7] != NULL &&
        strcmp(g_get_static_method_names[static_before + 7],
               "nativeOnUiResume") == 0);
  CHECK(g_get_static_method_sigs[static_before + 7] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 7],
               "()V") == 0);
  CHECK(g_get_static_method_rets[static_before + 7] != NULL);
  // S4-SF：2 个 debug native 探针（表内 UiResume 之后、Receiver 之前）。
  static const struct {
    const char* name;
    const char* sig;
  } kDebugProbes[] = {
      {"nativeOnDebugLog", "(Ljava/lang/String;)V"},
      {"nativeOnDebugDispatchProbe",
       "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V"},
  };
  for (size_t i = 0;
       i < sizeof(kDebugProbes) / sizeof(kDebugProbes[0]); ++i) {
    int k = static_before + 8 + (int)i;
    CHECK(g_get_static_method_clazzes[k] == FAKE_ACTIVITY_CLASS);
    CHECK(g_get_static_method_names[k] != NULL &&
          strcmp(g_get_static_method_names[k], kDebugProbes[i].name) == 0);
    CHECK(g_get_static_method_sigs[k] != NULL &&
          strcmp(g_get_static_method_sigs[k], kDebugProbes[i].sig) == 0);
    CHECK(g_get_static_method_rets[k] != NULL);
  }
  CHECK(g_get_static_method_clazzes[static_before + 10] ==
        FAKE_RECEIVER_CLASS);
  CHECK(g_get_static_method_names[static_before + 10] != NULL &&
        strcmp(g_get_static_method_names[static_before + 10],
               "nativeOnBroadcast") == 0);
  CHECK(g_get_static_method_sigs[static_before + 10] != NULL &&
        strcmp(g_get_static_method_sigs[static_before + 10],
               "(JLjava/lang/String;Landroid/content/Intent;)V") == 0);
  CHECK(g_get_static_method_rets[static_before + 10] != NULL);
}

// 第 3 段 W5：模板 5 类的 11 个转发桩。W5 的桩体只记日志（事件
// 分发是 W6 的事）；布尔桩返回安全默认 0（假），NULL env 是 no-op。
static void test_template_forwarders(void) {
  void* env = g_fake_jni_env_obj;
  setup_fake_jni();
  // 第 3 段 W10：handle 0 的转发器回退到活动句柄——本测试断言
  // “无活动时不分发”，须先把活动句柄清掉，否则前面的测试留下的
  // 句柄会让回退分发（事件 10–18 在 W6 之前无人注册，当前仍为
  // 0，但前提要钉死，不依赖测试顺序）。
  td_set_activity_handle(NULL);
  td_on_page_finished(env, NULL, 0, NULL, NULL);
  td_on_received_error(env, NULL, 0, NULL, 404, NULL, NULL);
  CHECK(td_on_should_override_url_loading(env, NULL, 0, NULL, NULL) == 0);
  td_on_progress_changed(env, NULL, 0, NULL, 50);
  CHECK(td_on_js_alert(env, NULL, 0, NULL, NULL, NULL, NULL) == 0);
  CHECK(td_on_js_confirm(env, NULL, 0, NULL, NULL, NULL, NULL) == 0);
  td_on_tts_init(env, NULL, 0, 0);
  td_on_tts_start(env, NULL, 0, NULL);
  td_on_tts_done(env, NULL, 0, NULL);
  td_on_tts_error(env, NULL, 0, NULL);
  CHECK(td_on_overlay_touch(env, NULL, 0, NULL, NULL) == 0);
  td_on_page_finished(NULL, NULL, 0, NULL, NULL);
  td_on_received_error(NULL, NULL, 0, NULL, 404, NULL, NULL);
  CHECK(td_on_should_override_url_loading(NULL, NULL, 0, NULL, NULL) == 0);
  td_on_progress_changed(NULL, NULL, 0, NULL, 50);
  CHECK(td_on_js_alert(NULL, NULL, 0, NULL, NULL, NULL, NULL) == 0);
  CHECK(td_on_js_confirm(NULL, NULL, 0, NULL, NULL, NULL, NULL) == 0);
  td_on_tts_init(NULL, NULL, 0, 0);
  td_on_tts_start(NULL, NULL, 0, NULL);
  td_on_tts_done(NULL, NULL, 0, NULL);
  td_on_tts_error(NULL, NULL, 0, NULL);
  CHECK(td_on_overlay_touch(NULL, NULL, 0, NULL, NULL) == 0);
}

// 第 3 段 W10：模板载体转发器的句柄回退（td_forwarder_handle）。
// 用户代码 `new` 出的载体实例走无参 <init>()V，mNativeHandle 恒为
// 0——转发器收到的 handle 因而为 0；单 Activity 应用里事件只属于
// 当前活动，故 0 句柄回退到全局活动句柄。无活动时仍不分发（旧行为）。
static void test_w10_forwarder_handle_fallback(void) {
  setup_fake_jni();
  td_test_reset_jni();
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h2_obj;
  void* h2 = &h2_obj;  // 无订阅句柄
  void* env = g_fake_jni_env_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  void* saved = td_activity_handle();  // 恢复现场，不影响后续测试
  td_event_register(h1, &cls, TD_EVENT_PAGE_FINISHED,
                    (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_JS_DIALOG, (void*)handler_record);

  // 无活动句柄：handle 0 不分发。
  td_set_activity_handle(NULL);
  g_h_calls = 0;
  td_on_page_finished(env, NULL, 0, FAKE_ACTIVITY_OBJ, FAKE_URI_STR);
  CHECK(g_h_calls == 0);

  // 有活动句柄：handle 0 回退到活动句柄，分发。
  td_set_activity_handle(h1);
  g_h_calls = 0;
  td_on_page_finished(env, NULL, 0, FAKE_ACTIVITY_OBJ, FAKE_URI_STR);
  CHECK(g_h_calls == 1);

  // 布尔型转发器同样回退（包 [url, msg] 均为非空假字符串，
  // handler_record 返回 a0+a1 != 0，js_alert 返回 1）。
  g_h_calls = 0;
  CHECK(td_on_js_alert(env, NULL, 0, FAKE_ACTIVITY_OBJ, FAKE_URI_STR,
                       FAKE_URI_STR, NULL) == 1);
  CHECK(g_h_calls == 1);

  // 显式句柄不回退：h2 无订阅，仍不分发。
  g_h_calls = 0;
  td_on_page_finished(env, NULL, (int64_t)(intptr_t)h2, FAKE_ACTIVITY_OBJ,
                      FAKE_URI_STR);
  CHECK(g_h_calls == 0);

  td_set_activity_handle(saved);
}

// 第 3 段 W6：11 个转发器的事件分发（设计 §7.1，事件 10–18）。
// 每个转发器发一次对应事件并断言包内容；布尔转发器断言返回值
// （脚本弹窗真值分支确认 JsResult、假值分支不确认；
// shouldOverrideUrlLoading 无事件、恒返 0）。
static void test_w6_forwarders(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h2_obj;
  void* h2 = &h2_obj;  // 无订阅句柄（脚本弹窗假分支用）
  void* env = g_fake_jni_env_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  int64_t h = (int64_t)(intptr_t)h1;
  int64_t h2i = (int64_t)(intptr_t)h2;

  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  td_event_register(h1, &cls, TD_EVENT_PAGE_FINISHED,
                    (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_PAGE_ERROR, (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_PAGE_PROGRESS,
                    (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_JS_DIALOG, (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_TTS_READY, (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_TTS_START, (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_TTS_DONE, (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_TTS_ERROR, (void*)handler_record);
  td_event_register(h1, &cls, TD_EVENT_OVERLAY_TOUCH,
                    (void*)handler_record);

  // (10) 网页加载完毕：包 [网址文本]。
  g_h_calls = 0;
  td_on_page_finished(env, NULL, h, FAKE_ACTIVITY_OBJ, FAKE_URI_STR);
  CHECK(g_h_calls == 1);
  TdString* url = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(url != NULL && url->data != NULL &&
        strcmp(url->data, "content://x/y") == 0);

  // (11) 网页加载失败：包 [网址文本, 错误码, 描述文本]。
  g_h_calls = 0;
  td_on_received_error(env, NULL, h, FAKE_ACTIVITY_OBJ, 404,
                       FAKE_PERM_JSTR, FAKE_URI_STR);
  CHECK(g_h_calls == 1);
  TdString* eurl = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(eurl != NULL && eurl->data != NULL &&
        strcmp(eurl->data, "content://x/y") == 0);
  CHECK(g_h_args[1] == 404);
  TdString* edesc = (TdString*)(uintptr_t)g_h_args[2];
  CHECK(edesc != NULL && edesc->data != NULL &&
        strcmp(edesc->data, "android.permission.CAMERA") == 0);

  // shouldOverrideUrlLoading：无事件，恒返 0（不拦截）。
  g_h_calls = 0;
  CHECK(td_on_should_override_url_loading(env, NULL, h, FAKE_ACTIVITY_OBJ,
                                          FAKE_URI_STR) == 0);
  CHECK(g_h_calls == 0);

  // (12) 网页加载进度：包 [网址文本（懒解析 getUrl）, 进度]。
  g_h_calls = 0;
  td_on_progress_changed(env, NULL, h, FAKE_ACTIVITY_OBJ, 50);
  CHECK(g_h_calls == 1);
  TdString* purl = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(purl != NULL && purl->data != NULL &&
        strcmp(purl->data, "content://x/y") == 0);
  CHECK(g_h_args[1] == 50);

  // (13) 网页脚本弹窗，真值分支：处理块返回真 -> JsResult.confirm
  // 被调、返回 1。onJsAlert 与 onJsConfirm 共用同一事件。
  g_h_calls = 0;
  int void_before = g_call_void_count;
  CHECK(td_on_js_alert(env, NULL, h, FAKE_ACTIVITY_OBJ, FAKE_URI_STR,
                       FAKE_PERM_JSTR, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_h_calls == 1);
  TdString* aurl = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(aurl != NULL && aurl->data != NULL &&
        strcmp(aurl->data, "content://x/y") == 0);
  TdString* amsg = (TdString*)(uintptr_t)g_h_args[1];
  CHECK(amsg != NULL && amsg->data != NULL &&
        strcmp(amsg->data, "android.permission.CAMERA") == 0);
  CHECK(g_call_void_count == void_before + 1);
  CHECK(g_call_void_method == g_confirm_mid);
  g_h_calls = 0;
  void_before = g_call_void_count;
  CHECK(td_on_js_confirm(env, NULL, h, FAKE_ACTIVITY_OBJ, FAKE_URI_STR,
                         FAKE_PERM_JSTR, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_h_calls == 1);
  CHECK(g_call_void_count == void_before + 1);
  CHECK(g_call_void_method == g_confirm_mid);

  // (13) 假值分支：无订阅的处理块 -> 返回 0，JsResult.confirm
  // 不被调（WebView 弹默认框）。
  void_before = g_call_void_count;
  CHECK(td_on_js_alert(env, NULL, h2i, FAKE_ACTIVITY_OBJ, FAKE_URI_STR,
                       FAKE_PERM_JSTR, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_call_void_count == void_before);
  CHECK(td_on_js_confirm(env, NULL, h2i, FAKE_ACTIVITY_OBJ, FAKE_URI_STR,
                         FAKE_PERM_JSTR, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_call_void_count == void_before);

  // (14) 语音合成就绪：包 [状态]，SUCCESS = 0。
  g_h_calls = 0;
  td_on_tts_init(env, NULL, h, 0);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[0] == 0);

  // (15/16/17) 语音朗读开始/完成/失败：包 [话语编号文本]。
  g_h_calls = 0;
  td_on_tts_start(env, NULL, h, FAKE_ACTION_JSTR);
  CHECK(g_h_calls == 1);
  TdString* s = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(s != NULL && s->data != NULL &&
        strcmp(s->data, "android.intent.action.BOOT_COMPLETED") == 0);
  g_h_calls = 0;
  td_on_tts_done(env, NULL, h, FAKE_ACTION_JSTR);
  CHECK(g_h_calls == 1);
  s = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(s != NULL && s->data != NULL &&
        strcmp(s->data, "android.intent.action.BOOT_COMPLETED") == 0);
  g_h_calls = 0;
  td_on_tts_error(env, NULL, h, FAKE_ACTION_JSTR);
  CHECK(g_h_calls == 1);
  s = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(s != NULL && s->data != NULL &&
        strcmp(s->data, "android.intent.action.BOOT_COMPLETED") == 0);

  // (18) 悬浮窗触摸：包 [动作, x, y]；动作经缓存槽 8，坐标经
  // float JNI getX/getY，截断为整数。
  g_call_int_ret = 0;  // ACTION_DOWN
  g_float_x = 120.7f;
  g_float_y = 80.2f;
  g_h_calls = 0;
  CHECK(td_on_overlay_touch(env, NULL, h, FAKE_ACTIVITY_OBJ,
                            FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[0] == 0);
  CHECK(g_h_args[1] == 120);
  CHECK(g_h_args[2] == 80);
  g_call_int_ret = 2;  // ACTION_MOVE
  g_float_x = 10.9f;
  g_float_y = 20.9f;
  g_h_calls = 0;
  CHECK(td_on_overlay_touch(env, NULL, h, FAKE_ACTIVITY_OBJ,
                            FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[0] == 2);
  CHECK(g_h_args[1] == 10);
  CHECK(g_h_args[2] == 20);
}

// 第 3 段 W5：JS 接口类的逐类注册（设计 §4.3）。JS 方法名/签名随
// 应用而定，进不了 td_register_carrier_natives 的静态表，故走此
// 通用助手：按点分名加载类，逐个探查后注册已声明的方法。
static void js_greet_stub(void) {}
static void js_add_stub(void) {}
// 第 3 段 W6：后端发射的 __td_js_methods 表（测试内强定义，覆盖
// td_runtime.c 的弱符号；fn_ptr 沿用本文件的两个 stub，
// fake_art_resolve 的断言才能按指针比对）。每类一个
// td_register_natives_for_class 调用，由 td_input_init 经
// td_register_js_methods 驱动（once-guard，见运行时）。
const TdJsMethodEntry __td_js_methods[] = {
    {"com.example.demo.JsBridge", "nativeJs_greet",
     "(JLjava/lang/String;)Ljava/lang/String;", (void*)js_greet_stub},
    {"com.example.demo.JsBridge", "nativeJs_add", "(JII)I",
     (void*)js_add_stub},
};
const int64_t __td_js_method_count = 2;
static void test_register_natives_for_class(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  g_loadclass_fail = 0;
  g_register_natives_ret = 0;
  g_register_natives_count = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  static const TdJNINativeMethod kJsMethods[] = {
      {"nativeJs_greet", "(JLjava/lang/String;)Ljava/lang/String;",
       (void*)js_greet_stub},
      {"nativeJs_add", "(JII)I", (void*)js_add_stub},
  };
  int reg_before = g_register_natives_count;
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge",
                                      kJsMethods, 2) == 2);
  CHECK(g_register_natives_count == reg_before + 2);
  CHECK(g_reg_native_clazz[reg_before + 0] == FAKE_JS_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 0], "nativeJs_greet") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 0],
               "(JLjava/lang/String;)Ljava/lang/String;") == 0);
  CHECK(g_reg_native_fns[reg_before + 0] == (void*)js_greet_stub);
  CHECK(g_reg_native_clazz[reg_before + 1] == FAKE_JS_CLASS);
  CHECK(strcmp(g_reg_native_names[reg_before + 1], "nativeJs_add") == 0);
  CHECK(strcmp(g_reg_native_sigs[reg_before + 1], "(JII)I") == 0);
  CHECK(g_reg_native_fns[reg_before + 1] == (void*)js_add_stub);
  CHECK(fake_art_resolve(FAKE_JS_CLASS, "nativeJs_greet",
                         "(JLjava/lang/String;)Ljava/lang/String;") ==
        (void*)js_greet_stub);
  // 未声明的方法跳过，其余照常注册。
  static const TdJNINativeMethod kJsPartial[] = {
      {"nativeJs_greet", "(JLjava/lang/String;)Ljava/lang/String;",
       (void*)js_greet_stub},
      {"nativeJs_missing", "(J)V", (void*)js_add_stub},
  };
  int reg2 = g_register_natives_count;
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge",
                                      kJsPartial, 2) == 1);
  CHECK(g_register_natives_count == reg2 + 1);
  CHECK(td_last_jni_error() == 0);  // 探查 miss 不是 JNI 错误
  // 类加载不到：-1，无注册。
  g_loadclass_fail = 1;
  int reg3 = g_register_natives_count;
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge",
                                      kJsMethods, 2) == -1);
  CHECK(g_register_natives_count == reg3);
  g_loadclass_fail = 0;
  // 非法参数：-1。
  CHECK(td_register_natives_for_class(NULL, kJsMethods, 2) == -1);
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge", NULL,
                                      2) == -1);
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge",
                                      kJsMethods, 0) == -1);
  g_find_class_fail_app_classes = 0;
}

// 第 3 段 W5：JS 接口实例的全局引用持有（设计 §4.3）：hold 计数、
// release-all、表满、上限 16；onDestroy 钩子释放（与接收器注销
// 同一钩子，C-8）。
static void test_js_interface_hold(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  // 无 JVM 时 hold 失败。
  CHECK(td_js_interface_hold(FAKE_ACTIVITY_OBJ) == 0);
  CHECK(td_js_interface_hold_count() == 0);
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(td_js_interface_hold_count() == 0);
  CHECK(td_js_interface_hold(FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_js_interface_hold(FAKE_NEW_OBJ) == 1);
  CHECK(td_js_interface_hold_count() == 2);
  CHECK(td_js_interface_hold(NULL) == 0);
  CHECK(td_js_interface_hold_count() == 2);
  td_js_interface_release_all();
  CHECK(td_js_interface_hold_count() == 0);
  // 表满：16 个成功，第 17 个失败。
  for (int i = 0; i < 16; ++i)
    CHECK(td_js_interface_hold(FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_js_interface_hold_count() == 16);
  CHECK(td_js_interface_hold(FAKE_ACTIVITY_OBJ) == 0);
  CHECK(td_js_interface_hold_count() == 16);
  // onDestroy 钩子释放全部持有（与接收器注销同一钩子）。
  CHECK(g_fake_callbacks.onDestroy != NULL);
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(td_js_interface_hold_count() == 0);
  td_test_reset_receiver();
}

// D-INT-46: registerReceiver overloads. On API 34+ the 2-arg overload
// throws SecurityException for a non-system broadcast (the 13th/14th
// device logs' "broadcast registerReceiver failed" for the custom
// PING action); the 3-arg overload with RECEIVER_EXPORTED is the
// working form. On older devices the 3-arg overload does not exist
// and the 2-arg form is correct. The fake models both worlds with
// the g_register_receiver_3arg_missing / g_register_receiver_2arg_throws
// controls (defaults: the API 34+ device).
static void test_register_receiver_api34(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString action = make_td_string("com.example.demo.PING");
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;

  // Device sequence: init fills the cache and registers the natives.
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);

  // (a) API 34+ device: the 3-arg overload is used with
  // RECEIVER_EXPORTED (2); the 2-arg overload is never called.
  g_reg_recv_2arg_used = 0;
  g_reg_recv_3arg_used = 0;
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  CHECK(g_reg_recv_3arg_used == 1);
  CHECK(g_reg_recv_2arg_used == 0);
  CHECK(g_reg_recv_flags == 2);  // RECEIVER_EXPORTED
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 9);
  td_test_reset_receiver();

  // (b) Older device (API < 34): the 3-arg overload does not exist,
  // so the 2-arg form is used and succeeds.
  g_register_receiver_3arg_missing = 1;
  g_register_receiver_2arg_throws = 0;
  g_reg_recv_2arg_used = 0;
  g_reg_recv_3arg_used = 0;
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  CHECK(g_reg_recv_3arg_used == 0);
  CHECK(g_reg_recv_2arg_used == 1);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);
  td_test_reset_receiver();
  g_register_receiver_3arg_missing = 0;
  g_register_receiver_2arg_throws = 1;

  // (c) 2-arg-only on API 34+ (the 13th/14th device failure,
  // reproduced on host): the call throws SecurityException, the
  // registration fails, the exception text is described, and no
  // receiver entry is committed.
  g_register_receiver_3arg_missing = 1;  // force the 2-arg path
  int describe_before = g_exception_describe_count;
  CHECK(td_register_receiver(h1, &action, 9) == 0);
  CHECK(g_exception_describe_count > describe_before);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);
  g_register_receiver_3arg_missing = 0;
  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
}

// D-INT-47: the Activity-destroy hook unregisters the broadcast
// receiver (V6 back-key exit leaked it: IntentReceiverLeaked ERROR
// on every exit, 16th device log). The receiver is registered in
// onCreate and must be unregistered in onDestroy; td_input_init wires
// the hook into callbacks->onDestroy.
static void test_receiver_unregister_on_destroy(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString action = make_td_string("com.example.demo.PING");
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;

  // td_input_init wires the destroy hook (not just the input-queue
  // pair): without it the leak fix is not installed at all.
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_fake_callbacks.onDestroy != NULL);

  // (a) Register, then destroy: exactly one unregisterReceiver call
  // on the activity, with the receiver's global ref, then one
  // DeleteGlobalRef of the same ref, and the table entry is gone.
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  CHECK(g_last_global_ref_input == FAKE_NEW_OBJ);
  void* receiver_global =
      (void*)((uintptr_t)g_last_global_ref_input + 0x1000);
  int method_before = g_get_method_count;
  int call_void_before = g_call_void_count;
  int delete_global_before = g_delete_global_ref_count;
  g_fake_callbacks.onDestroy(&g_fake_activity);
  // The unregisterReceiver probe ran once, on the Context class.
  // (The probe's method id/signature are recorded in dedicated
  // globals, not the 16-entry GetMethodID arrays: those are
  // cumulative across tests, so by this test the probe's index is
  // past the array -- reading it there segfaulted the first run.)
  CHECK(g_get_method_count == method_before + 1);
  CHECK(g_unregister_mid != NULL);
  CHECK(g_unregister_sig != NULL &&
        strcmp(g_unregister_sig,
               "(Landroid/content/BroadcastReceiver;)V") == 0);
  // Exactly one CallVoidMethod: unregisterReceiver(receiver).
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_call_void_obj == FAKE_ACTIVITY_OBJ);
  CHECK(g_call_void_method == g_unregister_mid);
  CHECK(g_call_void_arg0 == receiver_global);
  // The global refs are released (第 3 段 W6：receiver + filter 两
  // 个全局引用；假实现里两者同值 FAKE_NEW_OBJ + 0x1000），and the
  // receiver is unregistered.
  CHECK(g_delete_global_ref_count == delete_global_before + 2);
  CHECK(g_delete_global_ref_obj == receiver_global);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);

  // (b) Destroy twice: the second destroy is a silent no-op -- no
  // second unregisterReceiver, no second DeleteGlobalRef, no second
  // probe.
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_delete_global_ref_count == delete_global_before + 2);
  CHECK(g_get_method_count == method_before + 1);

  // (c) Destroy with no receiver ever registered: no JNI call at
  // all, no error, no log line (the hook checks the table first).
  td_test_reset_receiver();
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_delete_global_ref_count == delete_global_before + 2);
  CHECK(g_get_method_count == method_before + 1);

  // (d) Registration failed (2-arg-only on API 34+, the D-INT-46
  // case (c)): destroy must not call unregisterReceiver -- there is
  // nothing registered to unregister. The failed registration itself
  // rolled back two global refs (receiver + filter, 第 3 段 W6),
  // so the count is (a)'s 2 + the rollback's 2 = 4.
  g_register_receiver_3arg_missing = 1;  // force the 2-arg path
  CHECK(td_register_receiver(h1, &action, 9) == 0);
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_delete_global_ref_count == delete_global_before + 4);
  g_register_receiver_3arg_missing = 0;
  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();

  // (e) unregisterReceiver itself throws (receiver already gone):
  // the call still happens, the exception is described, the table
  // is cleared anyway, and a second destroy stays a no-op.
  g_raise_exception_in_call_void = 1;
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  int describe_before = g_exception_describe_count;
  int call_void_e = g_call_void_count;
  int delete_global_e = g_delete_global_ref_count;
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(g_call_void_count == call_void_e + 1);
  CHECK(g_exception_describe_count > describe_before);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);
  CHECK(g_delete_global_ref_count == delete_global_e + 2);
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(g_call_void_count == call_void_e + 1);
  g_raise_exception_in_call_void = 0;
  td_test_reset_receiver();
}

// D-INT-66: carrier field access (td_activity_field_get/set). The
// native `this` field read/write goes to the carrier (the canonical
// store), not the native object's stale copy: an int field round-trips
// through Get/SetIntField, an object field through Get/SetObjectField,
// and a bad table id fail-closes to 0 / no-op instead of crashing.
static void test_activity_field_carrier(void) {
  setup_fake_jni();
  td_test_reset_jni();
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  g_get_field_name = NULL;
  g_get_field_sig = NULL;
  g_get_int_field_ret = 42;
  g_get_int_field_count = 0;
  g_set_int_field_count = 0;
  g_set_int_field_value = 0;
  g_get_object_field_ret = FAKE_INTENT;
  g_get_object_field_count = 0;
  g_set_object_field_count = 0;
  g_set_object_field_value = NULL;
  // Int field get: 计数 (table 0, sig "I" table 1) -> 42; the
  // GetFieldID probe must carry the resolved name + descriptor.
  CHECK(td_activity_field_get(0, 1) == 42);
  CHECK(g_get_field_name != NULL &&
        strcmp(g_get_field_name, "计数") == 0);
  CHECK(g_get_field_sig != NULL && strcmp(g_get_field_sig, "I") == 0);
  CHECK(g_get_int_field_count == 1);
  // Int field set: 计数 = 7.
  td_activity_field_set(0, 1, 7);
  CHECK(g_set_int_field_count == 1);
  CHECK(g_set_int_field_value == 7);
  CHECK(g_set_int_field_id == FAKE_FIELD_ID);
  // Object field get/set: 意图对象 (table 2, sig table 3).
  CHECK(td_activity_field_get(2, 3) == (int64_t)(intptr_t)FAKE_INTENT);
  CHECK(g_get_object_field_count == 1);
  CHECK(g_get_field_name != NULL &&
        strcmp(g_get_field_name, "意图对象") == 0);
  CHECK(g_get_field_sig != NULL &&
        strcmp(g_get_field_sig, "Landroid/content/Intent;") == 0);
  td_activity_field_set(2, 3, (int64_t)(intptr_t)FAKE_INTENT);
  CHECK(g_set_object_field_count == 1);
  CHECK(g_set_object_field_value == FAKE_INTENT);
  CHECK(g_set_object_field_id == FAKE_FIELD_ID);
  // Fail-closed: a bad name id returns 0 and never reaches the
  // field slots.
  int before = g_get_int_field_count;
  CHECK(td_activity_field_get(99, 1) == 0);
  CHECK(g_get_int_field_count == before);
}

// D-INT-64: second entry in the same process — the receiver belongs
// to the Context that registered it. A new activity instance starting
// on top of a live one must not unregister the first instance's
// receiver when the second instance is destroyed (on device that
// throws IllegalArgumentException, "Receiver not registered", V19
// second-entry log 08:36:36.513). Only the owning instance's destroy
// unregisters, on the owner's own Context.
static void test_receiver_unregister_owner(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  static ANativeActivity g_fake_activity2;
  static ANativeActivityCallbacks g_fake_callbacks2;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  memset(&g_fake_callbacks2, 0, sizeof(g_fake_callbacks2));
  memset(&g_fake_activity2, 0, sizeof(g_fake_activity2));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  g_fake_activity2.callbacks = &g_fake_callbacks2;
  // D-INT-80: the second instance's jobject must differ from the
  // first's — the receiver owner token is the jobject now (not the
  // ANativeActivity*), so a shared clazz would make both instances
  // the same owner and item (a) would fail.
  g_fake_activity2.clazz = FAKE_ACTIVITY_OBJ2;
  g_fake_activity2.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString action = make_td_string("com.example.demo.PING");
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;

  // First instance: init + register. It owns the registration.
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_fake_callbacks.onDestroy != NULL);
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);

  // Second entry: a new instance starts on top of the live one.
  td_input_init(&g_fake_activity2);
  CHECK(g_fake_callbacks2.onDestroy != NULL);

  // (a) The second instance is destroyed first: it must NOT
  // unregister the first instance's receiver. No JNI call, no
  // global-ref release, table entry intact.
  int call_void_before = g_call_void_count;
  int delete_global_before = g_delete_global_ref_count;
  g_fake_callbacks2.onDestroy(&g_fake_activity2);
  CHECK(g_call_void_count == call_void_before);
  CHECK(g_delete_global_ref_count == delete_global_before);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);

  // (b) The owning first instance is destroyed: exactly one
  // unregisterReceiver, on the owner's Context, table cleared.
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_call_void_obj == FAKE_ACTIVITY_OBJ);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);
  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
}

// D-INT-106：二次进入后广播分发须走到当前实例的等待者表，而非
// 残留的旧句柄。2026-12-07 16:25:26 真机 log（pid 15006，
// D-INT-105 包 70a5ce01）：同进程第二次 activity init 打
// "broadcast receiver already registered"，handle 已换（首轮
// no handler 事件 9 句柄 0xb4000073b23050a0，次轮
// 0xb4000073b22f2090），接收器表仍指第一实例——广播若按表句柄
// 分发，当前实例的 获得广播 事件块与 下一次<获得广播> 等待者
// 永远收不到（广播按钮在重建后点按失效）。修法：分发时句柄取
// 当前活动（W10 同款），销毁当前实例时清空当前句柄、回退到表。
static void test_receiver_second_entry_broadcast(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  static ANativeActivity g_fake_activity2;
  static ANativeActivityCallbacks g_fake_callbacks2;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  memset(&g_fake_callbacks2, 0, sizeof(g_fake_callbacks2));
  memset(&g_fake_activity2, 0, sizeof(g_fake_activity2));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  g_fake_activity2.callbacks = &g_fake_callbacks2;
  // D-INT-80：第二实例的 jobject 须与第一实例不同。
  g_fake_activity2.clazz = FAKE_ACTIVITY_OBJ2;
  g_fake_activity2.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h2_obj;
  void* h2 = &h2_obj;
  TdString action = make_td_string("com.example.demo.PING");
  TdString cls = make_class_name("示例.应用.主窗口");
  void* env = g_fake_jni_env_obj;
  void* saved_handle = td_activity_handle();
  td_set_activity_handle(NULL);
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;

  // 第一实例：init + 注册（拥有者），事件订阅 h1。
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(g_fake_callbacks.onDestroy != NULL);
  CHECK(td_register_receiver(h1, &action, TD_EVENT_BROADCAST) == 1);
  td_event_register(h1, &cls, TD_EVENT_BROADCAST, (void*)handler_record);

  // 第二次进入：新实例 init，入口代码发布当前句柄 h2；重复注册
  // 被拒，表仍指 h1（D-INT-64 的既有行为）；事件订阅 h2。
  td_input_init(&g_fake_activity2);
  CHECK(g_fake_callbacks2.onDestroy != NULL);
  td_set_activity_handle(h2);
  CHECK(td_activity_handle() == h2);
  CHECK(td_register_receiver(h2, &action, TD_EVENT_BROADCAST) == 0);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == TD_EVENT_BROADCAST);
  td_event_register(h2, &cls, TD_EVENT_BROADCAST, (void*)handler_record);

  // 桥等待者各挂一个：h1（旧实例，停在后台）与 h2（当前实例）。
  void* w1 = td_bridge_next_broadcast(h1, &action, 0);
  void* w2 = td_bridge_next_broadcast(h2, &action, 0);
  CHECK(w1 != NULL && w2 != NULL);
  CHECK(td_task_state(w1) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(w2) == TD_TASK_STATE_PENDING);

  // (a) 广播到达：事件块走 h2，h2 的等待者完成，h1 的仍挂起。
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_PING_JSTR, FAKE_INTENT);
  CHECK(g_h_calls == 1);
  CHECK(g_h_handle == h2);
  CHECK(td_task_state(w2) == TD_TASK_STATE_OK);
  CHECK(td_task_state(w1) == TD_TASK_STATE_PENDING);

  // (b) 第二实例销毁：当前句柄清空（回退到表里的 h1），表不动；
  // 第二实例不得注销第一实例的接收器（D-INT-64）。
  g_fake_callbacks2.onDestroy(&g_fake_activity2);
  CHECK(td_activity_handle() == NULL);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);
  CHECK(lookup_handle == h1);

  // (c) 再来一次广播：回到第一实例（已恢复前台），h1 的等待者完成。
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_PING_JSTR, FAKE_INTENT);
  CHECK(g_h_calls == 1);
  CHECK(g_h_handle == h1);
  CHECK(td_task_state(w1) == TD_TASK_STATE_OK);

  // 收尾：销毁第一实例（拥有者注销），恢复现场。
  g_fake_callbacks.onDestroy(&g_fake_activity);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);
  td_set_activity_handle(saved_handle);
  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
}

// 第 2 件：测试日志镜像写应用私有目录文件 test-log.txt。
// 每行带 wall clock 时间戳 HH:MM:SS.mmm + 级别 I/W，写完即刷；
// 每次 init 清空重写；坏目录静默（只走 logcat，不崩）。
static char* read_test_log_file(const char* path) {
  FILE* f = fopen(path, "r");
  if (f == NULL) return NULL;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size < 0) {
    fclose(f);
    return NULL;
  }
  char* buf = (char*)malloc((size_t)size + 1);
  if (buf == NULL) {
    fclose(f);
    return NULL;
  }
  size_t n = fread(buf, 1, (size_t)size, f);
  fclose(f);
  buf[n] = '\0';
  return buf;
}

static void test_log_file_mirror(void) {
  const char* dir = "/tmp/td_test_log_mirror";
  mkdir(dir, 0700);  // 已存在也无妨
  char path[256];
  snprintf(path, sizeof(path), "%s/test-log.txt", dir);

  // (a) init 后 td_print 与 td_log（经 td_log_code_call_fail）都落
  // 文件，写完即刷（不关文件也能读到）。
  td_test_log_init_with_dir(dir);
  TdString msg = make_td_string("mirror hello");
  td_print(&msg);
  td_log_code_call_fail("probe_method", 7);
  char* content = read_test_log_file(path);
  CHECK(content != NULL);
  if (content != NULL) {
    CHECK(strstr(content, "mirror hello") != NULL);
    CHECK(strstr(content, "code call probe_method failed: call threw") !=
          NULL);
    // 时间戳形态：每行 HH:MM:SS.mmm + 级别（I/W）。
    int hh = -1, mm = -1, ss = -1, ms = -1;
    CHECK(sscanf(content, "%d:%d:%d.%d", &hh, &mm, &ss, &ms) == 4);
    CHECK(hh >= 0 && hh < 24 && mm >= 0 && mm < 60 && ss >= 0 &&
          ss < 60 && ms >= 0 && ms < 1000);
    CHECK(strstr(content, " I mirror hello") != NULL);
    CHECK(strstr(content, " W code call probe_method failed") != NULL);
    free(content);
  }

  // (b) 再次 init 清空重写：旧行消失，新行照常落。
  td_test_log_init_with_dir(dir);
  content = read_test_log_file(path);
  CHECK(content != NULL);
  if (content != NULL) {
    CHECK(content[0] == '\0');
    free(content);
  }
  TdString msg2 = make_td_string("mirror second");
  td_print(&msg2);
  content = read_test_log_file(path);
  CHECK(content != NULL);
  if (content != NULL) {
    CHECK(strstr(content, "mirror second") != NULL);
    CHECK(strstr(content, "mirror hello") == NULL);
    free(content);
  }

  // (c) 坏目录静默：init 不存在的深层目录不崩、td_print 照常，
  // 文件不存在（只走 logcat）。
  td_test_log_close();
  td_test_log_init_with_dir("/tmp/td_test_log_mirror/no/such/dir");
  TdString msg3 = make_td_string("mirror nowhere");
  td_print(&msg3);  // 不崩
  char bad_path[256];
  snprintf(bad_path, sizeof(bad_path),
           "/tmp/td_test_log_mirror/no/such/dir/test-log.txt");
  FILE* bad = fopen(bad_path, "r");
  CHECK(bad == NULL);
  if (bad != NULL) fclose(bad);

  td_test_log_close();
  remove(path);
}

// 第 3 段 W6：多动作接收器与用户注销（设计 §7.3）。同一接收
// 器实例挂多个动作：第二次注册重建 IntentFilter（NewObject +
// addAction）并用同一实例重注册；重复动作失败；按动作分发；注
// 销一个动作后其余仍通；注销全部后实例注销。
static void test_receiver_multi_action(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  TdString action_a = make_td_string("com.example.demo.PING");
  TdString action_b = make_td_string("com.example.demo.PONG");
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;

  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);

  // First action: instance + filter created, one registerReceiver.
  int new_before = g_new_object_count;
  CHECK(td_register_receiver(h1, &action_a, 9) == 1);
  CHECK(td_receiver_action_count() == 1);
  CHECK(g_new_object_count == new_before + 2);  // instance + filter
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 9);

  // Second action, same instance: the filter is rebuilt (one more
  // NewObject + an addAction), registerReceiver runs again with the
  // same receiver global ref, and the table holds two actions.
  new_before = g_new_object_count;
  int call_object_before = g_call_object_count;
  g_addaction_mid = NULL;
  CHECK(td_register_receiver(h1, &action_b, 10) == 1);
  CHECK(td_receiver_action_count() == 2);
  CHECK(g_new_object_count == new_before + 1);  // rebuilt filter only
  CHECK(g_addaction_mid != NULL);               // addAction resolved
  CHECK(g_call_object_count == call_object_before + 1);  // re-register
  CHECK(g_call_object_arg0 ==
        (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000));  // same instance
  CHECK(td_receiver_lookup("com.example.demo.PONG", &lookup_handle,
                           &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 10);

  // Duplicate action fails, table unchanged.
  CHECK(td_register_receiver(h1, &action_a, 9) == 0);
  CHECK(td_receiver_action_count() == 2);

  // Dispatch by action: PING -> event 9, PONG -> event 10.
  td_event_register(h1, &cls, 9, (void*)handler_record);
  td_event_register(h1, &cls, 10, (void*)handler_record);
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_PING_JSTR, NULL);
  CHECK(g_h_calls == 1);
  TdString* t = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(t != NULL && t->data != NULL &&
        strcmp(t->data, "com.example.demo.PING") == 0);
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_PONG_JSTR, NULL);
  CHECK(g_h_calls == 1);
  t = (TdString*)(uintptr_t)g_h_args[0];
  CHECK(t != NULL && t->data != NULL &&
        strcmp(t->data, "com.example.demo.PONG") == 0);

  // Unregister PING: filter rebuilt + re-registered, PONG still
  // dispatches, PING is dropped (warn, no fire).
  CHECK(td_unregister_receiver_action(h1, &action_a) == 1);
  CHECK(td_receiver_action_count() == 1);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_PONG_JSTR, NULL);
  CHECK(g_h_calls == 1);
  g_h_calls = 0;
  td_on_broadcast(env, NULL, 0, FAKE_PING_JSTR, NULL);
  CHECK(g_h_calls == 0);

  // Unregister an unknown action: false, no crash, table unchanged.
  TdString action_c = make_td_string("com.example.demo.NOPE");
  CHECK(td_unregister_receiver_action(h1, &action_c) == 0);
  CHECK(td_receiver_action_count() == 1);

  // Unregister the last action: the instance itself is unregistered
  // (one unregisterReceiver on the activity) and both global refs
  // are released; the table is empty.
  int call_void_before = g_call_void_count;
  int delete_global_before = g_delete_global_ref_count;
  CHECK(td_unregister_receiver_action(h1, &action_b) == 1);
  CHECK(td_receiver_action_count() == 0);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_call_void_method == g_unregister_mid);
  CHECK(g_delete_global_ref_count == delete_global_before + 2);
  CHECK(td_receiver_lookup("com.example.demo.PONG", &lookup_handle,
                           &lookup_event) == 0);
  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
}

// Count occurrences of `needle` in the captured td_log file
// (/tmp/td_runtime_test.log, stderr redirected there by main).
static int count_log_occurrences(const char* needle) {
  fflush(stderr);
  FILE* f = fopen("/tmp/td_runtime_test.log", "r");
  if (f == NULL) return -1;
  fseek(f, 0, SEEK_END);
  long size = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (size < 0) {
    fclose(f);
    return -1;
  }
  char* buf = (char*)malloc((size_t)size + 1);
  if (buf == NULL) {
    fclose(f);
    return -1;
  }
  size_t n = fread(buf, 1, (size_t)size, f);
  fclose(f);
  buf[n] = '\0';
  int count = 0;
  size_t len = strlen(needle);
  const char* p = buf;
  while ((p = strstr(p, needle)) != NULL) {
    ++count;
    p += len;
  }
  free(buf);
  return count;
}

// 第 3 段 W9：静态 receiver 与动态注册的同一动作两路分发（设计
// §7.3）。Android 为静态声明与动态注册各建一个接收器实例，两路都
// 走同一个 TieDirectReceiver.onReceive → nativeOnBroadcast →
// td_on_broadcast，不去重：同一广播到达两次，#获得广播 事件块执行
// 两次，logcat 出现两行 "broadcast received <动作>"。本测试在主机
// 侧模拟两路的两次调用（静态实例的调用与动态实例的调用在运行时
// 看不出区别——同一查表、同一 fire）。
static void test_receiver_static_and_dynamic_both_fire(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  TdString action_a = make_td_string("com.example.demo.PING");

  td_input_init(&g_fake_activity);
  CHECK(td_register_receiver(h1, &action_a, 9) == 1);
  td_event_register(h1, &cls, 9, (void*)handler_record);
  int before =
      count_log_occurrences("broadcast received com.example.demo.PING");
  CHECK(before >= 0);
  g_h_calls = 0;
  // Route 1: the dynamically-registered instance delivers.
  td_on_broadcast(env, NULL, 0, FAKE_PING_JSTR, NULL);
  // Route 2: the statically-declared instance delivers the same
  // broadcast (a separate TieDirectReceiver instance; the runtime
  // has no static/dynamic distinction — same lookup, same fire).
  td_on_broadcast(env, NULL, 0, FAKE_PING_JSTR, NULL);
  CHECK(g_h_calls == 2);
  int after =
      count_log_occurrences("broadcast received com.example.demo.PING");
  CHECK(after - before == 2);
  td_test_reset_receiver();
}

// 第 3 段 W6：启动活动并等待返回（设计 §7.2）。请求表登记 +
// Activity.startActivityForResult（缓存槽 9）；表满、异常、无
// JNIEnv 均返回假（异常时撤登记）。
static void test_start_activity_for_result(void) {
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;

  // No JNIEnv yet: false, no JNI call.
  CHECK(td_start_activity_for_result(h1, FAKE_INTENT, 3, 7) == 0);

  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  void* slot9 =
      td_jni_cached_method(TD_JNI_CACHE_START_ACTIVITY_FOR_RESULT);
  CHECK(slot9 != NULL);

  // NULL guards: false.
  CHECK(td_start_activity_for_result(NULL, FAKE_INTENT, 3, 7) == 0);
  CHECK(td_start_activity_for_result(h1, NULL, 3, 7) == 0);

  // Success: request registered, startActivityForResult called with
  // the Intent and the code (cache slot 9).
  int call_void_before = g_call_void_count;
  CHECK(td_start_activity_for_result(h1, FAKE_INTENT, 3, 7) == 1);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 7, &lookup_handle,
                          &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == 3);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_call_void_method == slot9);
  CHECK(g_call_void_arg0 == FAKE_INTENT);
  CHECK(g_call_void_arg1 == 7);
  td_request_remove(TD_REQUEST_ACTIVITY_RESULT, 7);

  // startActivityForResult throws: the registration is withdrawn,
  // false is returned.
  g_raise_exception_in_call_void = 1;
  CHECK(td_start_activity_for_result(h1, FAKE_INTENT, 3, 8) == 0);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 8, &lookup_handle,
                          &lookup_event) == 0);
  g_raise_exception_in_call_void = 0;
  g_exception_pending = 0;

  // Table full: all 16 slots taken, the start fails.
  for (int i = 0; i < 16; ++i)
    CHECK(td_request_register(TD_REQUEST_ACTIVITY_RESULT, 1000 + i, h1,
                              3) == 1);
  CHECK(td_start_activity_for_result(h1, FAKE_INTENT, 3, 7) == 0);
  for (int i = 0; i < 16; ++i)
    td_request_remove(TD_REQUEST_ACTIVITY_RESULT, 1000 + i);
}

// 第 3 段 W6：JS 接口 per-app 接线（设计 §4.3）。td_js_arg_string /
// td_js_result_string 往返；td_js_interface_wrap 建 DEX JS 类实例
// （<init>(J)V + 全局引用持有）；__td_js_methods 表由 td_input_init
// 经 td_register_js_methods 驱动（每方法一次 td_register_natives_for_class）。
static void test_js_w6(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;

  // No JNIEnv yet: wrap fails, conversions fail.
  TdString bridge_name = make_td_string("JsBridge");
  TdString empty_name = make_td_string("");
  CHECK(td_js_interface_wrap(h1, &bridge_name) == NULL);
  CHECK(td_js_arg_string(NULL, FAKE_URI_STR) == NULL);
  CHECK(td_js_result_string(NULL, NULL) == NULL);

  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);

  // String conversions round-trip through the fake jstrings.
  TdString* arg = td_js_arg_string(env, FAKE_URI_STR);
  CHECK(arg != NULL && arg->data != NULL &&
        strcmp(arg->data, "content://x/y") == 0);
  CHECK(td_js_arg_string(env, NULL) == NULL);
  void* back = td_js_result_string(env, arg);
  CHECK(back != NULL);
  CHECK(strcmp(g_new_string_utf_arg, "content://x/y") == 0);
  CHECK(td_js_result_string(env, NULL) == NULL);

  // Wrap: the DEX JS class is resolved by suffix swap from the
  // activity class, <init>(J)V is called with the handle, the
  // instance is held by global ref, and the global ref is returned.
  int hold_before = td_js_interface_hold_count();
  int new_before = g_new_object_count;
  void* wrapped = td_js_interface_wrap(h1, &bridge_name);
  CHECK(wrapped != NULL);
  CHECK(wrapped == (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000));
  CHECK(g_new_object_count == new_before + 1);
  CHECK(g_new_object_method != NULL);  // <init>(J)V
  CHECK(g_new_object_arg == h1);
  CHECK(td_js_interface_hold_count() == hold_before + 1);

  // NULL / empty name: no wrap.
  CHECK(td_js_interface_wrap(NULL, &bridge_name) == NULL);
  CHECK(td_js_interface_wrap(h1, NULL) == NULL);
  CHECK(td_js_interface_wrap(h1, &empty_name) == NULL);

  // The __td_js_methods table walk: td_input_init (above) already
  // drove it once (once-guard); both table methods are registered
  // with the table's trampoline stubs.
  CHECK(fake_art_resolve(FAKE_JS_CLASS, "nativeJs_greet",
                         "(JLjava/lang/String;)Ljava/lang/String;") ==
        (void*)js_greet_stub);
  CHECK(fake_art_resolve(FAKE_JS_CLASS, "nativeJs_add", "(JII)I") ==
        (void*)js_add_stub);
  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
}

// Request table: update-in-place, lookup, remove, full -> 0.
// ---------------------------------------------------------------------------
// Exception -> error code (stage-3 W2, catch boundary).
// ---------------------------------------------------------------------------
static void test_exception_code(void) {
  setup_fake_jni();
  // The GetMethodID recording is cumulative across tests and only
  // keeps 16 entries: reset the counter so this test's probes land
  // inside the recording window (this test runs last in main).
  g_get_method_count = 0;
  g_getname_mid = NULL;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  void* env = td_jni_env();
  CHECK(env != NULL);
  static const TdExceptionMapping kMappings[2] = {
      {"java/io/IOException", 2},
      {"java/lang/NullPointerException", 3},
  };
  td_set_last_jni_error(0);

  // No exception pending -> 0, last error untouched, nothing described.
  int described_before = g_exception_describe_count;
  CHECK(td_jni_exception_code(env, kMappings, 2) == 0);
  CHECK(td_last_jni_error() == 0);
  CHECK(g_exception_describe_count == described_before);

  // Mapped exception: describe first, clear, mapped code.
  g_fake_class_name_override = "java.io.IOException";
  g_exception_pending = 1;
  int cleared_before = g_exception_clear_count;
  CHECK(td_jni_exception_code(env, kMappings, 2) == 2);
  CHECK(g_exception_pending == 0);
  CHECK(g_exception_describe_count == described_before + 1);
  CHECK(g_exception_clear_count == cleared_before + 1);
  CHECK(td_last_jni_error() == 2);
  // getName was resolved with the exact JNI signature.
  CHECK(g_getname_mid != NULL);
  CHECK(g_get_method_count > 0);
  CHECK(strcmp(g_get_method_names[g_get_method_count - 1], "getName") ==
        0);
  CHECK(strcmp(g_get_method_sigs[g_get_method_count - 1],
               "()Ljava/lang/String;") == 0);
  // C7：getName 须在 GetObjectClass(异常类) 得到的 Class 类对象上查
  // （ART 语义；旧查法在异常类自身上查，恒失败、恒回通用码 1）。
  CHECK(g_get_method_clazzes[g_get_method_count - 1] ==
        FAKE_JAVA_LANG_CLASS);

  // Unmapped exception -> generic code 1.
  g_fake_class_name_override = "java.lang.IllegalStateException";
  g_exception_pending = 1;
  CHECK(td_jni_exception_code(env, kMappings, 2) == 1);
  CHECK(g_exception_pending == 0);
  CHECK(td_last_jni_error() == 1);

  // Empty table -> generic code 1.
  g_fake_class_name_override = "java.io.IOException";
  g_exception_pending = 1;
  CHECK(td_jni_exception_code(env, NULL, 0) == 1);
  CHECK(td_last_jni_error() == 1);

  // getName lookup fails (fresh NoSuchMethodError): still the generic
  // code, and the fresh exception is cleared, not left pending.
  g_get_method_id_null_names[0] = "getName";
  g_get_method_id_null_count = 1;
  g_fake_class_name_override = "java.io.IOException";
  g_exception_pending = 1;
  CHECK(td_jni_exception_code(env, kMappings, 2) == 1);
  CHECK(g_exception_pending == 0);
  CHECK(td_last_jni_error() == 1);
  g_get_method_id_null_count = 0;
  g_fake_class_name_override = NULL;
}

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

// D-INT-80: Activity-carrier entry (td_activity_init). The pure
// Activity path has no ANativeActivity: the VM comes from JNI_OnLoad
// (System.loadLibrary runs it), the activity is a jobject global ref,
// and td_activity_jobject() returns that ref (never the native
// clazz). NULL env / NULL activity / no VM all fail closed.
static void test_activity_carrier_init(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();  // pure Activity state: no native activity
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  g_register_natives_count = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;

  // No VM yet (JNI_OnLoad never ran): fail-closed, no ref taken.
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(td_activity_jobject() == NULL);
  CHECK(td_activity_init(NULL, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(td_activity_init(env, NULL) == 0);

  // JNI_OnLoad (System.loadLibrary) saves the VM + fills the cache.
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  // The activity jobject is the NewGlobalRef result (input + 0x1000
  // in the fake), not the raw jobject.
  void* activity_ref = (void*)((uintptr_t)FAKE_ACTIVITY_OBJ + 0x1000);
  // D-75 H1: td_activity_init takes the activity ref first and then
  // builds the Handler, so the LAST NewGlobalRef input is now the
  // Handler local (FAKE_NEW_OBJ), not the activity — the activity
  // ref itself is still proven by the td_activity_jobject() CHECK
  // below.
  CHECK(g_last_global_ref_input == FAKE_NEW_OBJ);
  CHECK(td_ui_handler() == (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000));
  CHECK(td_activity_jobject() == activity_ref);

  // The three new carrier natives are registered (the fake declares
  // them static): destroy + dispatchTouchEvent/dispatchKeyEvent.
  // nativeOnActivityCreate / nativeOnStart are backend-generated and
  // resolve through the static Java_* exports, so they are not here.
  int found_destroy = 0, found_touch = 0, found_key = 0;
  for (int i = 0; i < g_register_natives_count; ++i) {
    if (strcmp(g_reg_native_names[i], "nativeOnDestroy") == 0) {
      CHECK(strcmp(g_reg_native_sigs[i], "(Landroid/app/Activity;)V") == 0);
      CHECK(g_reg_native_fns[i] == (void*)td_activity_destroy);
      found_destroy = 1;
    }
    if (strcmp(g_reg_native_names[i], "nativeOnTouchEvent") == 0) {
      CHECK(strcmp(g_reg_native_sigs[i],
                   "(JLandroid/view/MotionEvent;)Z") == 0);
      CHECK(g_reg_native_fns[i] == (void*)td_on_touch_event);
      found_touch = 1;
    }
    if (strcmp(g_reg_native_names[i], "nativeOnKeyEvent") == 0) {
      CHECK(strcmp(g_reg_native_sigs[i],
                   "(JLandroid/view/KeyEvent;)Z") == 0);
      CHECK(g_reg_native_fns[i] == (void*)td_on_key_event);
      found_key = 1;
    }
  }
  CHECK(found_destroy && found_touch && found_key);

  // mNativeHandle write targets the activity jobject (the global
  // ref), not a native clazz: GetObjectClass saw the ref.
  static char h1_obj;
  void* h1 = &h1_obj;
  td_set_activity_handle(h1);
  CHECK(g_get_object_class_arg == activity_ref);
  CHECK(td_activity_handle() == h1);

  // Second instance: the stored ref is updated, the old one
  // released (one DeleteGlobalRef of the old ref).
  int del_before = g_delete_global_ref_count;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ2) == 1);
  void* activity_ref2 = (void*)((uintptr_t)FAKE_ACTIVITY_OBJ2 + 0x1000);
  CHECK(td_activity_jobject() == activity_ref2);
  CHECK(g_delete_global_ref_count == del_before + 1);
  CHECK(g_delete_global_ref_obj == activity_ref);

  g_find_class_fail_app_classes = 0;
  td_test_reset_activity();  // leave a clean slate for later tests
}

// D-75 H1 (S4-D75-5 (a)): td_activity_init builds the UI Handler once
// (Looper.getMainLooper() -> new Handler(looper) -> global ref) and
// degrades without panicking when creation fails. Each failure
// injection is the negative control for the success assertions on the
// same setup: with creation disabled (the pre-fix shape: no Handler
// built at all) td_ui_handler() stays NULL and the §B assertions fail.
static void test_ui_handler_create_d75_h1(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  // The fake NewGlobalRef result for the Handler (input + 0x1000),
  // mirroring the activity-ref arithmetic in test_activity_carrier_init.
  void* handler_ref = (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000);

  // §A: no JVM — td_activity_init fails closed, no Handler exists.
  CHECK(td_ui_handler() == NULL);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(td_ui_handler() == NULL);

  // §B: fake JVM — init succeeds and the Handler is built exactly once.
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  g_new_object_count = 0;
  int cso0 = g_call_static_object_count;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_call_static_object_count == cso0 + 1);
  CHECK(g_call_static_object_clazz ==
        td_jni_cached_class(TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER));
  CHECK(g_call_static_object_method ==
        td_jni_cached_method(TD_JNI_CACHE_LOOPER_GET_MAIN_LOOPER));
  CHECK(g_call_static_object_method == g_getmainlooper_mid);
  CHECK(g_new_object_count == 1);
  CHECK(g_new_object_clazz ==
        td_jni_cached_class(TD_JNI_CACHE_HANDLER_INIT));
  CHECK(g_new_object_method ==
        td_jni_cached_method(TD_JNI_CACHE_HANDLER_INIT));
  CHECK(g_new_object_arg == FAKE_LOOPER);
  CHECK(td_ui_handler() == handler_ref);
  // §B2: a second activity instance reuses the same Handler
  // (looper-bound, not instance-bound): no second getMainLooper,
  // no second NewObject, and only the old activity ref is released.
  g_new_object_count = 0;
  cso0 = g_call_static_object_count;
  int del_before = g_delete_global_ref_count;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ2) == 1);
  CHECK(td_ui_handler() == handler_ref);
  CHECK(g_new_object_count == 0);
  CHECK(g_call_static_object_count == cso0);
  CHECK(g_delete_global_ref_count == del_before + 1);

  // §C: getMainLooper fails — init still succeeds (degrade, no
  // panic), handler stays NULL; clearing the failure retries on the
  // next init.
  td_test_reset_jni();
  td_test_reset_activity();
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  g_call_static_object_fail = 1;
  g_exception_pending = 0;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() == NULL);
  g_call_static_object_fail = 0;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() == handler_ref);

  // §D: new Handler fails — the same degrade shape; retry succeeds.
  td_test_reset_jni();
  td_test_reset_activity();
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  g_new_object_count = 0;
  g_new_object_fail = 1;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() == NULL);
  CHECK(g_new_object_count == 1);  // the attempt happened
  g_new_object_fail = 0;
  g_new_object_count = 0;
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() == handler_ref);
  CHECK(g_new_object_count == 1);

  // §E: td_input_init (NativeActivity path) builds no Handler —
  // the cache slots still fill, the pump installs, handler stays NULL.
  td_test_reset_jni();
  td_test_reset_activity();
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_ui_handler() == NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST) != NULL);

  g_find_class_fail_app_classes = 0;
  td_test_reset_activity();  // leave a clean slate for later tests
}

// D-INT-80: dispatchTouchEvent / dispatchKeyEvent native halves.
// Same event numbers and pack shapes as the input pump (td_on_input):
// touch DOWN/MOVE/UP -> events 7/8/9 with a 2-slot (x, y) pack,
// key DOWN/UP -> events 5/6 with a 1-slot keyCode pack. BACK DOWN
// finishes once via Activity.finish() (no ANativeActivity on this
// path) and never fires #按键按下.
static void test_activity_carrier_dispatch(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h2_obj;
  void* h2 = &h2_obj;  // unregistered handle
  TdString cls = make_class_name("示例.应用.主窗口");
  int64_t h1i = (int64_t)(intptr_t)h1;
  int64_t h2i = (int64_t)(intptr_t)h2;

  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  td_set_activity_handle(h1);
  td_event_register(h1, &cls, TD_EVENT_KEY_DOWN, (void*)handler_ev5);
  td_event_register(h1, &cls, TD_EVENT_KEY_UP, (void*)handler_ev6);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_DOWN, (void*)handler_ev7);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_MOVE, (void*)handler_ev8);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_UP, (void*)handler_ev9);
  memset(g_ev_calls, 0, sizeof(g_ev_calls));

  // Touch DOWN (120.7, 80.2) -> event 7, truncated (120, 80).
  g_call_int_ret = 0;  // ACTION_DOWN
  g_float_x = 120.7f;
  g_float_y = 80.2f;
  CHECK(td_on_touch_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_ev_calls[7] == 1);
  CHECK(g_h_args[0] == 120);
  CHECK(g_h_args[1] == 80);

  // Touch MOVE -> event 8; UP -> event 9.
  g_call_int_ret = 2;  // ACTION_MOVE
  g_float_x = 10.9f;
  g_float_y = 20.9f;
  CHECK(td_on_touch_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_ev_calls[8] == 1);
  CHECK(g_h_args[0] == 10);
  CHECK(g_h_args[1] == 20);
  g_call_int_ret = 1;  // ACTION_UP
  CHECK(td_on_touch_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_ev_calls[9] == 1);

  // Unknown action (3 = ACTION_CANCEL): not consumed, no event.
  g_call_int_ret = 3;
  CHECK(td_on_touch_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_ev_calls[7] == 1 && g_ev_calls[8] == 1 && g_ev_calls[9] == 1);

  // NULL env / NULL event: no-op, not consumed.
  CHECK(td_on_touch_event(NULL, NULL, h1i, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(td_on_touch_event(env, NULL, h1i, NULL) == 0);

  // Key DOWN 66 -> event 5, arg keyCode; UP 67 -> event 6.
  g_call_int_ret = 0;  // ACTION_DOWN
  g_key_code_ret = 66;
  CHECK(td_on_key_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_ev_calls[5] == 1);
  CHECK(g_h_args[0] == 66);
  g_call_int_ret = 1;  // ACTION_UP
  g_key_code_ret = 67;
  CHECK(td_on_key_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_ev_calls[6] == 1);
  CHECK(g_h_args[0] == 67);

  // handle 0 falls back to the activity handle (h1): fires event 5.
  g_call_int_ret = 0;
  g_key_code_ret = 66;
  CHECK(td_on_key_event(env, NULL, 0, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_ev_calls[5] == 2);

  // Unregistered handle: the fire finds nothing, not consumed.
  g_call_int_ret = 0;
  g_key_code_ret = 66;
  CHECK(td_on_key_event(env, NULL, h2i, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_ev_calls[5] == 2);

  // BACK DOWN: consumed, finishes via Activity.finish() (the JNI
  // branch: no ANativeActivity on this path, so the native finish
  // count does not move), no #按键按下. Second BACK: still consumed,
  // but no second finish (g_td_finished guard, D-INT-64).
  int finish_before = g_activity_finish_count;
  int call_void_before = g_call_void_count;
  g_call_int_ret = 0;  // ACTION_DOWN
  g_key_code_ret = 4;  // AKEYCODE_BACK
  CHECK(td_on_key_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_activity_finish_count == finish_before);
  CHECK(g_ev_calls[5] == 2);
  CHECK(g_call_void_count == call_void_before + 1);  // Activity.finish()
  CHECK(g_call_void_obj == td_activity_jobject());
  CHECK(g_finish_mid != NULL);
  CHECK(g_call_void_method == g_finish_mid);
  CHECK(g_finish_sig != NULL && strcmp(g_finish_sig, "()V") == 0);
  g_call_int_ret = 0;
  g_key_code_ret = 4;
  CHECK(td_on_key_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_call_void_count == call_void_before + 1);

  g_call_int_ret = -1;
  g_key_code_ret = -1;
  g_find_class_fail_app_classes = 0;
  td_test_reset_activity();
}

// D-INT-118: 分发决策只看“是否订阅”，不看处理块的 x0。void 处理
// 块的 x0 未定义（后端不在 void return 时清零），bridge-demo 的触
// 摸处理块在步进路径上末尾留 x0=0 → 旧代码 native 返 0 → super 被
// 跳过 → 缎带 onClick 永不触发。handler_zero 模拟 void 处理块留 0：
// 处理块跑过，但 x0 为 0。
static int g_zero_calls;
static int64_t handler_zero(void* h, int64_t a0, int64_t a1, int64_t a2,
                            int64_t a3, int64_t a4, int64_t a5, int64_t a6) {
  (void)h;
  (void)a0;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  ++g_zero_calls;
  return 0;
}

static void test_dispatch_subscribed_dint118(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h2_obj;
  void* h2 = &h2_obj;  // 无订阅句柄
  TdString cls = make_class_name("示例.应用.主窗口");
  int64_t h1i = (int64_t)(intptr_t)h1;
  int64_t h2i = (int64_t)(intptr_t)h2;

  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  td_set_activity_handle(h1);

  // td_event_has_handler：注册前无订阅为 0。
  CHECK(td_event_has_handler(h1, TD_EVENT_TOUCH_DOWN) == 0);
  CHECK(td_event_has_handler(NULL, TD_EVENT_TOUCH_DOWN) == 0);
  td_event_register(h1, &cls, TD_EVENT_TOUCH_DOWN, (void*)handler_zero);
  td_event_register(h1, &cls, TD_EVENT_KEY_DOWN, (void*)handler_zero);
  td_event_register(h1, &cls, TD_EVENT_OVERLAY_TOUCH, (void*)handler_zero);
  // 注册后为 1；别事件号/别句柄/NULL 句柄仍为 0。
  CHECK(td_event_has_handler(h1, TD_EVENT_TOUCH_DOWN) == 1);
  CHECK(td_event_has_handler(h1, TD_EVENT_KEY_DOWN) == 1);
  CHECK(td_event_has_handler(h1, TD_EVENT_OVERLAY_TOUCH) == 1);
  CHECK(td_event_has_handler(h1, TD_EVENT_TOUCH_UP) == 0);
  CHECK(td_event_has_handler(h2, TD_EVENT_TOUCH_DOWN) == 0);
  CHECK(td_event_has_handler(NULL, TD_EVENT_TOUCH_DOWN) == 0);

  // fire 的返回值仍是处理块的 x0（0），与分发决策分离：分发看订
  // 阅，不看 fire 的返回值。
  g_zero_calls = 0;
  CHECK(td_event_fire(h1, TD_EVENT_TOUCH_DOWN, NULL) == 0);
  CHECK(g_zero_calls == 1);

  // 触摸 DOWN：零返回值处理块仍跑过，且 dispatch 返回 1（透传到
  // View 树）。旧代码返 0。
  g_zero_calls = 0;
  g_call_int_ret = 0;  // ACTION_DOWN
  g_float_x = 120.7f;
  g_float_y = 80.2f;
  CHECK(td_on_touch_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_zero_calls == 1);

  // 按键 DOWN：同款。
  g_zero_calls = 0;
  g_call_int_ret = 0;  // ACTION_DOWN
  g_key_code_ret = 66;
  CHECK(td_on_key_event(env, NULL, h1i, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_zero_calls == 1);

  // 悬浮窗触摸：同款。
  g_zero_calls = 0;
  g_call_int_ret = 0;  // ACTION_DOWN
  g_float_x = 120.7f;
  g_float_y = 80.2f;
  CHECK(td_on_overlay_touch(env, NULL, h1i, FAKE_ACTIVITY_OBJ,
                            FAKE_ACTIVITY_OBJ) == 1);
  CHECK(g_zero_calls == 1);

  // 输入泵：零返回值处理块仍记 handled=1（finishEvent 消费）。
  td_on_input_queue_created(&g_fake_activity, FAKE_QUEUE);
  g_predispatch_ret = 0;
  static FakeEvent touch_down = {2, 0, 0, 120.7f, 80.9f};
  g_event_script[0] = &touch_down;
  g_event_script_len = 1;
  g_event_script_pos = 0;
  g_finish_event_count = 0;
  g_zero_calls = 0;
  CHECK(td_on_input(1, 0, NULL) == 1);
  CHECK(g_zero_calls == 1);
  CHECK(g_finish_event_count == 1);
  CHECK(g_finish_event_handled == 1);
  td_on_input_queue_destroyed(&g_fake_activity, FAKE_QUEUE);

  // 无订阅：四路皆 0（行为不变）。
  g_zero_calls = 0;
  g_call_int_ret = 0;  // ACTION_DOWN
  g_float_x = 120.7f;
  g_float_y = 80.2f;
  CHECK(td_on_touch_event(env, NULL, h2i, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_zero_calls == 0);
  g_key_code_ret = 66;
  CHECK(td_on_key_event(env, NULL, h2i, FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_zero_calls == 0);
  CHECK(td_on_overlay_touch(env, NULL, h2i, FAKE_ACTIVITY_OBJ,
                            FAKE_ACTIVITY_OBJ) == 0);
  CHECK(g_zero_calls == 0);

  g_call_int_ret = -1;
  g_key_code_ret = -1;
  g_find_class_fail_app_classes = 0;
  td_test_reset_activity();
}

// D-INT-80: nativeOnDestroy runtime half (td_activity_destroy).
// Registers a receiver on the Activity path (owner = the activity
// jobject), then destroys: exactly one unregisterReceiver on the
// owner's Context, table cleared; a second destroy is a no-op.
static void test_activity_carrier_destroy(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString action = make_td_string("com.example.demo.PING");

  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  void* activity_ref = td_activity_jobject();
  CHECK(activity_ref != NULL);
  CHECK(td_register_receiver(h1, &action, 9) == 1);
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 1);

  int call_void_before = g_call_void_count;
  int delete_global_before = g_delete_global_ref_count;
  td_activity_destroy(env, NULL, activity_ref);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_call_void_obj == activity_ref);
  CHECK(g_call_void_method == g_unregister_mid);
  CHECK(g_delete_global_ref_count == delete_global_before + 2);
  CHECK(td_receiver_lookup("com.example.demo.PING", &lookup_handle,
                           &lookup_event) == 0);

  // Second destroy: no-op (table already cleared).
  td_activity_destroy(env, NULL, activity_ref);
  CHECK(g_call_void_count == call_void_before + 1);
  CHECK(g_delete_global_ref_count == delete_global_before + 2);

  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
  td_test_reset_activity();
}

// D-INT-83: Activity-carrier JS bridge + $code class load. The pure
// Activity path has no ANativeActivity (g_td_activity == NULL), so
// every runtime path that resolves the activity must go through
// td_activity_jobject(). Before this fix, td_jni_load_app_class and
// td_js_interface_wrap both checked g_td_activity and failed on this
// path: the JS bridge class never registered, the wrap never built
// the shadow instance, and the $code holder class never loaded -- so
// $code$0 never ran (no setLayerType/clients/loadUrl) and the
// WebView stayed an empty white view. The permission-rationale path
// had the same shape (permanent denial never detected); it is not
// asserted here (no fake rationale hook), only fixed alongside.
static void test_activity_carrier_js_w83(void) {
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();  // pure Activity state: no native activity
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;  // device-loader model (D-INT-42)
  g_register_natives_count = 0;
  g_loadclass_fail = 0;
  g_register_natives_ret = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  static char h1_obj;
  void* h1 = &h1_obj;

  // No VM yet: both paths fail closed.
  TdString bridge_name = make_td_string("JsBridge");
  CHECK(td_js_interface_wrap(h1, &bridge_name) == NULL);
  static const TdJNINativeMethod kJsMethods[] = {
      {"nativeJs_greet", "(JLjava/lang/String;)Ljava/lang/String;",
       (void*)js_greet_stub},
      {"nativeJs_add", "(JII)I", (void*)js_add_stub},
  };
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge",
                                      kJsMethods, 2) == -1);

  // JNI_OnLoad + td_activity_init: the activity is a jobject global
  // ref; g_td_activity stays NULL on this path.
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_activity_jobject() != NULL);
  // td_activity_init already drove the __td_js_methods table walk
  // (once-guard): both table methods registered via load_app_class.
  CHECK(fake_art_resolve(FAKE_JS_CLASS, "nativeJs_greet",
                         "(JLjava/lang/String;)Ljava/lang/String;") ==
        (void*)js_greet_stub);
  CHECK(fake_art_resolve(FAKE_JS_CLASS, "nativeJs_add", "(JII)I") ==
        (void*)js_add_stub);

  // Direct: app-class load works on the Activity path.
  int reg_before = g_register_natives_count;
  CHECK(td_register_natives_for_class("com.example.demo.JsBridge",
                                      kJsMethods, 2) == 2);
  CHECK(g_register_natives_count == reg_before + 2);
  CHECK(g_reg_native_clazz[reg_before + 0] == FAKE_JS_CLASS);
  CHECK(g_reg_native_clazz[reg_before + 1] == FAKE_JS_CLASS);

  // Wrap: the DEX JS class is resolved by suffix swap from the
  // activity class, <init>(J)V is called with the handle, the
  // instance is held by global ref, and the global ref is returned.
  int hold_before = td_js_interface_hold_count();
  int new_before = g_new_object_count;
  void* wrapped = td_js_interface_wrap(h1, &bridge_name);
  CHECK(wrapped != NULL);
  CHECK(wrapped == (void*)((uintptr_t)FAKE_NEW_OBJ + 0x1000));
  CHECK(g_new_object_count == new_before + 1);
  CHECK(g_new_object_method != NULL);  // <init>(J)V
  CHECK(g_new_object_arg == h1);
  CHECK(td_js_interface_hold_count() == hold_before + 1);

  g_find_class_fail_app_classes = 0;
  td_test_reset_receiver();
  td_test_reset_activity();
}

// ---------------------------------------------------------------------------
// 第 4 阶段 C6：运行时调度器（td_task_* helper + 工作池 + 独立线程 +
// UI 恢复投递）。入口函数按生成代码的形态写：读帧 __state 分发，段 0
// 调 td_task_await_register 登记/取快值，未决则置下一段号后 return
// （Suspend），恢复段再登记取终值后完成自己。测试在主线程上热启动
// （直接调入口函数），再由主线程/另一线程完成被等任务、显式排空 UI
// 队列，断言恢复的线程。帧由测试 calloc 64 字节，运行时在终态时释放
// （complete/fail 转移时、恢复跑后清理、td_task_finish），故测试在
// 终态后不再读帧（只读任务对象与共享状态）。
// ---------------------------------------------------------------------------

// 64 字节测试帧（固定前缀 48 + __result 8 + 8 余量），按 TD_TASK_FRAME_*
// 偏移读写。
static void* c6_make_frame(void) { return calloc(1, 64); }

static int32_t c6_frame_i32(void* frame, int off) {
  int32_t v;
  memcpy(&v, (char*)frame + off, 4);
  return v;
}

static void c6_frame_set_i32(void* frame, int off, int32_t v) {
  memcpy((char*)frame + off, &v, 4);
}

static void* c6_frame_ptr(void* frame, int off) {
  void* v;
  memcpy(&v, (char*)frame + off, sizeof(void*));
  return v;
}

static void c6_entry_noop(void* frame) { (void)frame; }

// C6 共享状态（入口函数与测试主线之间；入口在任意线程上跑，只写
// 自己的槽位，测试主线轮询读——单字对齐访问，见 D-60）。
static void* g_c6_awaited;
static void* g_c6_awaited2;
static int64_t g_c6_wait_result;
static float g_c6_wait_f32;
static double g_c6_wait_f64;
static int g_c6_wait_runs;
static pthread_t g_c6_wait_thread;
static void* g_c6_pool_outer;
static pthread_t g_c6_helper_thread;
static int g_c6_helper_created;
static int g_c6_b_done;
static int g_c6_pool_started;
static pthread_t g_c6_pool_thread1;
static pthread_t g_c6_pool_thread2;
static int g_c6_pool_thread2_set;
static int g_c6_nested_home;
static void* g_c6_ded_awaited_a;
static void* g_c6_ded_awaited_b;
static void* g_c6_ded_awaited_c;  // 场景 I：运行中取消的被等任务
static int g_c6_ded_started_a;
static int g_c6_ded_started_b;
static int g_c6_ded_started_c;    // 场景 I：恢复段已开始（在睡）
static int g_c6_ded_done_a;
static int g_c6_ded_done_b;
static int g_c6_ded_done_c;       // 场景 I：恢复段已返回
static int32_t g_c6_ded_c_state_read;      // 场景 I：睡醒后读到的帧 __state
static int g_c6_ded_c_cancelled_read;      // 场景 I：睡醒后读到的帧 __cancelled
static pthread_t g_c6_ded_thread_a;
static pthread_t g_c6_ded_thread_b;
static struct timespec g_c6_ded_start_a;
static struct timespec g_c6_ded_end_a;
static struct timespec g_c6_ded_start_b;
static struct timespec g_c6_ded_end_b;

// 轮询一个 int 标志到置位（timeout_ms 上限，超时即返回，由调用方
// CHECK 断言——测试永不挂死）。
static void c6_wait_flag(volatile int* flag, int timeout_ms) {
  int waited = 0;
  while (*flag == 0 && waited < timeout_ms) {
    usleep(1000);
    waited += 1;
  }
}

static int c6_timespec_before(const struct timespec* a,
                              const struct timespec* b) {
  if (a->tv_sec != b->tv_sec) return a->tv_sec < b->tv_sec;
  return a->tv_nsec < b->tv_nsec;
}

// 等待一个整数任务（int64 变体）：快值直接取，未决登记后挂起，失败/
// 取消已在帧前缀传播时直接返回（任务已终态，见 D-48/D-60）。
static void c6_entry_wait_int(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  ++g_c6_wait_runs;
  g_c6_wait_thread = pthread_self();
  int64_t v = td_task_await_register(g_c6_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_c6_wait_result = v;
  td_task_complete(self);
}

static void c6_entry_wait_f32(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  float v = td_task_await_register_f32(g_c6_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_c6_wait_f32 = v;
  td_task_complete(self);
}

static void c6_entry_wait_f64(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  double v = td_task_await_register_f64(g_c6_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_c6_wait_f64 = v;
  td_task_complete(self);
}

// 池探针嵌套任务：在池线程上恢复，JNIEnv 应已缓存（不再 attach）。
static void c6_entry_pool_nested(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  (void)td_jni_env();
  int64_t v = td_task_await_register(g_c6_awaited2, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_awaited2)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  (void)v;
  g_c6_pool_thread2 = pthread_self();
  g_c6_pool_thread2_set = 1;
  td_task_complete(self);
}

// 池探针外层任务：恢复段跑在归属池线程上，首次调 JNI 应 attach，
// 并在池线程上再创建一个任务（归属应是同一池线程编号）。
static void c6_entry_pool_outer(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  int64_t v = td_task_await_register(g_c6_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  (void)v;
  (void)td_jni_env();
  g_c6_pool_thread1 = pthread_self();
  g_c6_pool_started = 1;
  void* nframe = c6_make_frame();
  void* nested = td_task_new(nframe, c6_entry_pool_nested);
  g_c6_nested_home = td_task_home_sched(nested);
  c6_entry_pool_nested(nframe);  // 热启动第 0 段（登记后挂起）
  td_task_finish(nested);
  td_task_complete(self);
}

// 在 helper 线程（未知线程 → 归属工作池，轮询）上创建外层任务并
// 热启动第 0 段。
static void* c6_helper_create_outer(void* arg) {
  (void)arg;
  g_c6_helper_thread = pthread_self();
  void* frame = c6_make_frame();
  void* outer = td_task_new(frame, c6_entry_pool_outer);
  g_c6_pool_outer = outer;
  c6_entry_pool_outer(frame);
  td_task_finish(outer);  // 挂起：无操作（D-61）
  g_c6_helper_created = 1;
  return NULL;
}

// 在另一线程上完成被等任务（跨线程投递）。
static void* c6_helper_complete(void* arg) {
  (void)arg;
  td_task_complete(g_c6_awaited);
  g_c6_b_done = 1;
  return NULL;
}

// 独立线程探针：恢复段睡 500ms，与另一独立任务重叠执行。
static void c6_entry_ded_a(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  int64_t v = td_task_await_register(g_c6_ded_awaited_a, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_ded_awaited_a)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  (void)v;
  (void)td_jni_env();
  g_c6_ded_thread_a = pthread_self();
  clock_gettime(CLOCK_MONOTONIC, &g_c6_ded_start_a);
  g_c6_ded_started_a = 1;
  usleep(500000);
  clock_gettime(CLOCK_MONOTONIC, &g_c6_ded_end_a);
  g_c6_ded_done_a = 1;
  td_task_complete(self);
}

static void c6_entry_ded_b(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  int64_t v = td_task_await_register(g_c6_ded_awaited_b, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_ded_awaited_b)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  (void)v;
  (void)td_jni_env();
  g_c6_ded_thread_b = pthread_self();
  clock_gettime(CLOCK_MONOTONIC, &g_c6_ded_start_b);
  g_c6_ded_started_b = 1;
  usleep(500000);
  clock_gettime(CLOCK_MONOTONIC, &g_c6_ded_end_b);
  g_c6_ded_done_b = 1;
  td_task_complete(self);
}

// 场景 I：运行中取消探针。恢复段睡 300ms（模拟长段）；主线在其
// 睡眠中取消本任务。睡醒后读帧字段（帧必须仍有效——运行中取消不
// 得释放帧，D-62），见取消标志后直接返回（不完成自己；任务已由
// 取消置为终态，帧由 run_entry 跑后清理释放）。
static void c6_entry_ded_c(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  int64_t v = td_task_await_register(g_c6_ded_awaited_c, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c6_ded_awaited_c)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  (void)v;
  (void)td_jni_env();
  g_c6_ded_started_c = 1;
  usleep(300000);
  // 帧必须仍有效：取消写进帧的标志（__state=-1、__cancelled=1）应
  // 可读；旧实现会在此读到已释放的帧（use-after-free）。
  g_c6_ded_c_state_read = c6_frame_i32(frame, TD_TASK_FRAME_STATE);
  g_c6_ded_c_cancelled_read = ((char*)frame)[TD_TASK_FRAME_CANCELLED];
  if (g_c6_ded_c_cancelled_read != 0) {
    g_c6_ded_done_c = 1;
    return;
  }
  g_c6_ded_done_c = 1;
  td_task_complete(self);
}

static void test_task_scheduler_c6(void) {
  // 取消码取值（S4-C9 (c)：负值，与用户码 >= 0、通用码 1 均不重叠）。
  CHECK(TD_TASK_CANCELLED == -1);
  CHECK(TD_TASK_CANCELLED < 0);
  CHECK(TD_TASK_CANCELLED != 1);
  // 空任务语义（D-60）：无任务可等，视同已决，不挂起。
  CHECK(td_task_is_done(NULL) == 1);
  CHECK(td_task_state(NULL) == -1);
  CHECK(td_task_error_code(NULL) == 0);
  CHECK(td_task_error_message(NULL) == NULL);
  CHECK(td_task_home_sched(NULL) == -1);

  // 池大小 = 在线 CPU 数（夹取 [1, 64]）。
  long cpus = sysconf(_SC_NPROCESSORS_ONLN);
  if (cpus < 1) cpus = 4;
  if (cpus > 64) cpus = 64;
  CHECK(td_task_pool_size() == (int32_t)cpus);

  // A. 前缀初值与归属（主线程创建 → UI 线程 0）；快值直接回值。
  void* bframe = c6_make_frame();
  void* b = td_task_new(bframe, c6_entry_noop);
  CHECK(td_task_home_sched(b) == TD_TASK_HOME_UI);
  CHECK(c6_frame_i32(bframe, TD_TASK_FRAME_STATE) == 0);
  CHECK(c6_frame_ptr(bframe, TD_TASK_FRAME_TASK) == b);
  CHECK(c6_frame_i32(bframe, TD_TASK_FRAME_ERR_CODE) == 0);
  CHECK(c6_frame_ptr(bframe, TD_TASK_FRAME_ERR_MSG) == NULL);
  CHECK(((char*)bframe)[TD_TASK_FRAME_CANCELLED] == 0);
  CHECK(c6_frame_i32(bframe, TD_TASK_FRAME_HOME_SCHED) ==
        TD_TASK_HOME_UI);
  CHECK(td_task_is_done(b) == 0);
  CHECK(td_task_state(b) == TD_TASK_STATE_PENDING);
  CHECK(td_task_error_code(b) == 0);
  int64_t r42 = 42;
  memcpy((char*)bframe + TD_TASK_FRAME_RESULT, &r42, 8);
  td_task_complete(b);  // 结果已在帧 __result，不带结果参数（D-48）
  CHECK(td_task_is_done(b) == 1);
  CHECK(td_task_state(b) == TD_TASK_STATE_OK);
  // 帧已由 complete 释放（此后不读 bframe）。
  g_c6_awaited = b;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* wframe = c6_make_frame();
  void* w = td_task_new(wframe, c6_entry_wait_int);
  c6_entry_wait_int(wframe);  // 热启动第 0 段：已成功任务直接回值
  CHECK(g_c6_wait_result == 42);
  CHECK(g_c6_wait_runs == 1);
  CHECK(td_task_is_done(w) == 1);
  CHECK(td_task_state(w) == TD_TASK_STATE_OK);
  td_task_finish(w);  // 终态：释放帧（热启动调用点的责任，D-61）
  CHECK(td_task_cancel(w) == 0);  // 已终态：取消是 no-op

  // B. f32/f64 变体（D-53）：位模式断言（数值转换会算错）。
  void* b32frame = c6_make_frame();
  void* b32 = td_task_new(b32frame, c6_entry_noop);
  float f32v = 1.5f;
  memcpy((char*)b32frame + TD_TASK_FRAME_RESULT, &f32v, 4);
  td_task_complete(b32);
  g_c6_awaited = b32;
  g_c6_wait_f32 = 0.0f;
  void* w32frame = c6_make_frame();
  void* w32 = td_task_new(w32frame, c6_entry_wait_f32);
  c6_entry_wait_f32(w32frame);
  CHECK(g_c6_wait_f32 == 1.5f);
  CHECK(td_task_is_done(w32) == 1);
  td_task_finish(w32);
  void* b64frame = c6_make_frame();
  void* b64 = td_task_new(b64frame, c6_entry_noop);
  double f64v = 2.5;
  memcpy((char*)b64frame + TD_TASK_FRAME_RESULT, &f64v, 8);
  td_task_complete(b64);
  g_c6_awaited = b64;
  g_c6_wait_f64 = 0.0;
  void* w64frame = c6_make_frame();
  void* w64 = td_task_new(w64frame, c6_entry_wait_f64);
  c6_entry_wait_f64(w64frame);
  CHECK(g_c6_wait_f64 == 2.5);
  CHECK(td_task_is_done(w64) == 1);
  td_task_finish(w64);

  // C. 失败传播：等待者得同一错误码/信息，并转失败态。
  static TdString c6_err_msg = {NULL, 12, "演示错误"};
  void* fbframe = c6_make_frame();
  void* fb = td_task_new(fbframe, c6_entry_noop);
  td_task_fail(fb, 42, &c6_err_msg);
  CHECK(td_task_state(fb) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(fb) == 42);
  CHECK(td_task_error_message(fb) == &c6_err_msg);
  g_c6_awaited = fb;
  void* fwframe = c6_make_frame();
  void* fw = td_task_new(fwframe, c6_entry_wait_int);
  c6_entry_wait_int(fwframe);  // 登记时直接传播，不挂起
  CHECK(c6_frame_i32(fwframe, TD_TASK_FRAME_ERR_CODE) == 42);
  CHECK(c6_frame_ptr(fwframe, TD_TASK_FRAME_ERR_MSG) == &c6_err_msg);
  CHECK(td_task_is_done(fw) == 1);
  CHECK(td_task_state(fw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(fw) == 42);
  CHECK(td_task_error_message(fw) == &c6_err_msg);
  td_task_finish(fw);

  // D. 取消传播：等待者得取消（帧 __cancelled=1、err_code=-1）。
  void* cbframe = c6_make_frame();
  void* cb = td_task_new(cbframe, c6_entry_noop);
  CHECK(td_task_cancel(cb) == 1);  // 首次取消成功
  CHECK(td_task_cancel(cb) == 0);  // 重复取消是 no-op
  CHECK(td_task_state(cb) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(cb) == TD_TASK_CANCELLED);
  g_c6_awaited = cb;
  void* cwframe = c6_make_frame();
  void* cw = td_task_new(cwframe, c6_entry_wait_int);
  c6_entry_wait_int(cwframe);
  CHECK(((char*)cwframe)[TD_TASK_FRAME_CANCELLED] != 0);
  CHECK(c6_frame_i32(cwframe, TD_TASK_FRAME_ERR_CODE) ==
        TD_TASK_CANCELLED);
  CHECK(td_task_state(cw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(cw) == TD_TASK_CANCELLED);
  td_task_finish(cw);

  // E. 归属投递：UI 线程创建的任务恢复在 UI 线程（本线程排空）。
  void* ebframe = c6_make_frame();
  void* eb = td_task_new(ebframe, c6_entry_noop);
  int64_t e7 = 7;
  memcpy((char*)ebframe + TD_TASK_FRAME_RESULT, &e7, 8);
  g_c6_awaited = eb;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* ewframe = c6_make_frame();
  void* ew = td_task_new(ewframe, c6_entry_wait_int);
  c6_entry_wait_int(ewframe);  // 第 0 段：登记，未决，挂起
  CHECK(g_c6_wait_runs == 1);
  CHECK(td_task_is_done(ew) == 0);
  td_task_finish(ew);  // 挂起：无操作（D-61）
  CHECK(td_task_is_done(ew) == 0);
  g_c6_b_done = 0;
  pthread_t completer;
  CHECK(pthread_create(&completer, NULL, c6_helper_complete, NULL) == 0);
  c6_wait_flag(&g_c6_b_done, 5000);
  CHECK(g_c6_b_done == 1);
  pthread_join(completer, NULL);
  CHECK(td_task_is_done(eb) == 1);
  // 恢复只入队、未内联执行：等待者尚未再跑，UI 队列深 1。
  CHECK(g_c6_wait_runs == 1);
  CHECK(td_task_ui_queue_depth() == 1);
  // 显式排空（宿主/无 looper 路径）：恢复在排空线程（= UI 线程）上跑。
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(g_c6_wait_result == 7);
  CHECK(td_task_is_done(ew) == 1);
  CHECK(pthread_equal(g_c6_wait_thread, pthread_self()));
  CHECK(td_task_ui_queue_depth() == 0);

  // F. 挂起中取消：取消返回 1，等待者以已取消完成；帧由取消直接
  //    释放（挂起中，入口未在执行，D-62），不投递恢复；此后完成被
  //    等任务不再唤醒等待者。
  void* fb2frame = c6_make_frame();
  void* fb2 = td_task_new(fb2frame, c6_entry_noop);
  g_c6_awaited = fb2;
  g_c6_wait_runs = 0;
  void* fw2frame = c6_make_frame();
  void* fw2 = td_task_new(fw2frame, c6_entry_wait_int);
  c6_entry_wait_int(fw2frame);  // 登记，挂起
  CHECK(g_c6_wait_runs == 1);
  td_task_finish(fw2);  // 热启动调用点：挂起，置 suspended（D-62）
  CHECK(td_task_cancel(fw2) == 1);
  CHECK(td_task_state(fw2) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(fw2) == TD_TASK_CANCELLED);
  CHECK(td_task_cancel(fw2) == 0);
  // 无恢复投递（帧已由取消释放，入口不再运行）；排空后入口不重跑。
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 1);
  CHECK(td_task_is_done(fw2) == 1);
  // 被等任务完成：已摘掉的等待者不再被唤醒。
  td_task_complete(fb2);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 1);

  // G. 工作池：后台线程创建的任务归属池；恢复在同一池线程上；
  //    池线程首次调 JNI 时 attach，停池退出时 detach。
  g_get_env_ret = 0;
  g_get_env_detach_nonmain = 1;  // 非主线程 GetEnv 报 -2 → attach
  int attach_before = g_attach_count;
  int detach_before = g_jni_detach_count;
  void* gbframe = c6_make_frame();
  void* gb = td_task_new(gbframe, c6_entry_noop);
  g_c6_awaited = gb;
  void* gb2frame = c6_make_frame();
  void* gb2 = td_task_new(gb2frame, c6_entry_noop);
  g_c6_awaited2 = gb2;
  g_c6_helper_created = 0;
  g_c6_pool_started = 0;
  g_c6_pool_thread2_set = 0;
  pthread_t helper;
  CHECK(pthread_create(&helper, NULL, c6_helper_create_outer, NULL) == 0);
  c6_wait_flag(&g_c6_helper_created, 5000);
  CHECK(g_c6_helper_created == 1);
  // 注意：此时不 join helper——它已退出但未 join（僵尸态），其
  // pthread_t 在 join 前不会被复用；下面的比较（恢复线程不是
  // helper 线程）依赖这一点。若先 join，池工作线程可能复用同一
  // pthread_t 值，使比较误报。
  // 外层任务已挂起（登记在 awaited 上），归属为某一池线程。
  void* outer = g_c6_pool_outer;
  int32_t outer_home = td_task_home_sched(outer);
  CHECK(outer_home >= 1 && outer_home <= td_task_pool_size());
  // 完成被等任务 → 恢复投递到归属池线程。
  td_task_complete(gb);
  c6_wait_flag(&g_c6_pool_started, 5000);
  CHECK(g_c6_pool_started == 1);
  // 恢复跑在池线程上（非主线程、非 helper 线程）。
  CHECK(!pthread_equal(g_c6_pool_thread1, pthread_self()));
  CHECK(!pthread_equal(g_c6_pool_thread1, g_c6_helper_thread));
  // 嵌套任务归属同一池线程（在池线程上创建）。
  CHECK(g_c6_nested_home == outer_home);
  // 池线程已 attach（外层恢复段调了 td_jni_env）。
  CHECK(g_attach_count - attach_before == 1);
  // 嵌套任务的恢复也在同一池线程上（亲和）。
  td_task_complete(gb2);
  c6_wait_flag(&g_c6_pool_thread2_set, 5000);
  CHECK(g_c6_pool_thread2_set == 1);
  CHECK(pthread_equal(g_c6_pool_thread2, g_c6_pool_thread1));
  CHECK(g_attach_count - attach_before == 1);  // 嵌套段用缓存 env
  pthread_join(helper, NULL);  // 池线程身份已断言完，此刻才 join
  // 停池：存量跑完（已跑完），线程退出并 detach；live 归 0。
  td_task_pool_stop();
  td_task_pool_wait_stopped();
  CHECK(td_task_pool_live_workers() == 0);
  CHECK(g_jni_detach_count - detach_before ==
        g_attach_count - attach_before);
  // 停池后可重复停/等（幂等）。
  td_task_pool_stop();
  td_task_pool_wait_stopped();
  CHECK(td_task_pool_live_workers() == 0);

  // H. 独立线程：两任务并行执行，各自独占线程；终态后线程回收。
  void* dfa_frame = c6_make_frame();
  void* dfa = td_task_new(dfa_frame, c6_entry_noop);
  g_c6_ded_awaited_a = dfa;
  void* dfb_frame = c6_make_frame();
  void* dfb = td_task_new(dfb_frame, c6_entry_noop);
  g_c6_ded_awaited_b = dfb;
  void* da_frame = c6_make_frame();
  void* da = td_task_new_dedicated(da_frame, c6_entry_ded_a);
  void* db_frame = c6_make_frame();
  void* db = td_task_new_dedicated(db_frame, c6_entry_ded_b);
  int32_t home_a = td_task_home_sched(da);
  int32_t home_b = td_task_home_sched(db);
  CHECK(home_a > td_task_pool_size());
  CHECK(home_b > td_task_pool_size());
  CHECK(home_a != home_b);
  // 热启动第 0 段（主线程上登记后挂起）。
  g_c6_ded_started_a = 0;
  g_c6_ded_started_b = 0;
  g_c6_ded_done_a = 0;
  g_c6_ded_done_b = 0;
  c6_entry_ded_a(da_frame);
  c6_entry_ded_b(db_frame);
  td_task_finish(da);
  td_task_finish(db);
  int d_attach_before = g_attach_count;
  int d_detach_before = g_jni_detach_count;
  // 两被等任务都完成 → 两独立线程同时恢复。
  td_task_complete(dfa);
  td_task_complete(dfb);
  c6_wait_flag(&g_c6_ded_started_a, 5000);
  c6_wait_flag(&g_c6_ded_started_b, 5000);
  CHECK(g_c6_ded_started_a == 1);
  CHECK(g_c6_ded_started_b == 1);
  // 并行进行中：两线程都存活（各睡 500ms，主线在 200ms 内轮询到）。
  int live_waited = 0;
  while (td_task_dedicated_live_count() != 2 && live_waited < 200) {
    usleep(2000);
    live_waited += 2;
  }
  CHECK(td_task_dedicated_live_count() == 2);
  CHECK(!pthread_equal(g_c6_ded_thread_a, g_c6_ded_thread_b));
  CHECK(!pthread_equal(g_c6_ded_thread_a, pthread_self()));
  CHECK(!pthread_equal(g_c6_ded_thread_b, pthread_self()));
  // 执行区间重叠（各睡 500ms，先后启动差远小于 500ms）。
  c6_wait_flag(&g_c6_ded_done_a, 5000);
  c6_wait_flag(&g_c6_ded_done_b, 5000);
  CHECK(g_c6_ded_done_a == 1);
  CHECK(g_c6_ded_done_b == 1);
  CHECK(c6_timespec_before(&g_c6_ded_start_a, &g_c6_ded_end_b));
  CHECK(c6_timespec_before(&g_c6_ded_start_b, &g_c6_ded_end_a));
  // 终态后线程回收（轮询 live 归 0）。
  int dead_waited = 0;
  while (td_task_dedicated_live_count() != 0 && dead_waited < 5000) {
    usleep(2000);
    dead_waited += 2;
  }
  CHECK(td_task_dedicated_live_count() == 0);
  CHECK(g_attach_count - d_attach_before == 2);
  CHECK(g_jni_detach_count - d_detach_before == 2);

  // I. 运行中取消（D-62）：段执行中取消不释放帧、不投递恢复；
  //    段睡醒后读帧仍有效、见取消标志后返回，帧由跑后清理释放。
  void* dfc_frame = c6_make_frame();
  void* dfc = td_task_new(dfc_frame, c6_entry_noop);
  g_c6_ded_awaited_c = dfc;
  void* dc_frame = c6_make_frame();
  void* dc = td_task_new_dedicated(dc_frame, c6_entry_ded_c);
  CHECK(td_task_home_sched(dc) > td_task_pool_size());
  g_c6_ded_started_c = 0;
  g_c6_ded_done_c = 0;
  c6_entry_ded_c(dc_frame);  // 热启动第 0 段（登记后挂起）
  td_task_finish(dc);
  int i_attach_before = g_attach_count;
  int i_detach_before = g_jni_detach_count;
  td_task_complete(dfc);  // 恢复投递到独立线程
  c6_wait_flag(&g_c6_ded_started_c, 5000);
  CHECK(g_c6_ded_started_c == 1);
  usleep(100000);  // 段睡眠中（运行中）取消
  CHECK(td_task_cancel(dc) == 1);
  CHECK(td_task_state(dc) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(dc) == TD_TASK_CANCELLED);
  // 运行中取消不投递恢复（入口自己在恢复点退出，不需要再跑一次）。
  CHECK(td_task_ui_queue_depth() == 0);
  c6_wait_flag(&g_c6_ded_done_c, 5000);
  CHECK(g_c6_ded_done_c == 1);
  // 睡醒后读到的帧字段是取消写的值（帧未被提前释放）。
  CHECK(g_c6_ded_c_state_read == -1);
  CHECK(g_c6_ded_c_cancelled_read != 0);
  CHECK(td_task_is_done(dc) == 1);
  int i_dead_waited = 0;
  while (td_task_dedicated_live_count() != 0 && i_dead_waited < 5000) {
    usleep(2000);
    i_dead_waited += 2;
  }
  CHECK(td_task_dedicated_live_count() == 0);
  CHECK(g_attach_count - i_attach_before == 1);
  CHECK(g_jni_detach_count - i_detach_before == 1);

  // 收尾：恢复 fake JNI 缺省，重置调度器状态（池已停，幂等）。
  g_get_env_detach_nonmain = 0;
  g_get_env_ret = 0;
  td_test_reset_tasks();
}

// D-75 H2: td_task_ui_wake 两档分发（Handler.post / eventfd 回退）。
// §B 用真 JNI post 路径（fake CallBooleanMethod 计数）断言 UI/池/
// Binder 三线程调 wake 各 post 一次（每次完成前队已排空——H3 的合
// 并协议下连续入队只 post 一次，见 H3 §1；此处每次完成前先排空，
// 故三线程的 post 各计一次）；§E 断言 post 失败（返假/抛异
// 常）时本次唤醒丢失、不 panic、队列留待显式排空。负面对照：修前
// 形态下 wake 从不调 post，§B 的计数断言（==1/2/3）与 §E 的计数
// 断言（==1）全部失败（已在修前跑过：11 项失败）；§C 断言 Handler
// 未建时走旧路（不 post、只入队、显式排空取走）；§D 用 post 测试
// 替身逐次核对入参（env/Handler/方法 id/Runnable/调用线程；与 §B
// 同款，每次完成前先排空）。
//
// 每等待者独立的 awaited 槽（帧偏移 56：__result 占 48+8，c6 帧
// 64 字节，56 起 8 字节空闲）：c6_entry_wait_int 读全局 g_c6_awaited，
// 三个等待者一批排空时会全去等最后一对的任务；本入口从帧里取自己
// 的 awaited，各自恢复才诚实。
#define D75_FRAME_AWAITED 56
static int g_d75_wait_runs;
static int64_t g_d75_wait_result;

static void d75_entry_wait_int(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  void* awaited;
  memcpy(&awaited, (char*)frame + D75_FRAME_AWAITED, sizeof(awaited));
  ++g_d75_wait_runs;
  int64_t v = td_task_await_register(awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_d75_wait_result = v;
  td_task_complete(self);
}

// 结果恒为 7 的被等任务（c6_entry_noop，不跑入口，直接完成）。
static void* d75_make_awaited(void) {
  void* frame = c6_make_frame();
  void* awaited = td_task_new(frame, c6_entry_noop);
  int64_t r7 = 7;
  memcpy((char*)frame + TD_TASK_FRAME_RESULT, &r7, 8);
  return awaited;
}

// UI 归属的等待者：调用方须是 UI 线程；热启动第 0 段登记后挂起。
static void* d75_make_ui_waiter(void* awaited) {
  void* frame = c6_make_frame();
  memcpy((char*)frame + D75_FRAME_AWAITED, &awaited, sizeof(awaited));
  void* waiter = td_task_new(frame, d75_entry_wait_int);
  d75_entry_wait_int(frame);
  td_task_finish(waiter);
  return waiter;
}

// 池线程完成器：helper（未知）线程上创建，外层任务归属池；第 0 段
// 挂起在触发任务上，恢复段跑在池工作线程上，在那里完成 UI 等待者
// 的被等任务——wake 从池线程调起。
static void* g_d75_pool_trigger;
static void* g_d75_pool_awaited;
static void* g_d75_pool_outer;
static volatile int g_d75_pool_created;
static volatile int g_d75_pool_resumed;
static pthread_t g_d75_pool_thread;
static pthread_t g_d75_pool_helper_thread;

static void d75_entry_pool_complete(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  int64_t v = td_task_await_register(g_d75_pool_trigger, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_d75_pool_trigger)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  (void)v;
  g_d75_pool_thread = pthread_self();
  td_task_complete(g_d75_pool_awaited);
  g_d75_pool_resumed = 1;
  td_task_complete(self);
}

static void* d75_helper_create_pool_completer(void* arg) {
  (void)arg;
  g_d75_pool_helper_thread = pthread_self();
  void* frame = c6_make_frame();
  void* outer = td_task_new(frame, d75_entry_pool_complete);
  g_d75_pool_outer = outer;
  d75_entry_pool_complete(frame);
  td_task_finish(outer);
  g_d75_pool_created = 1;
  return NULL;
}

// Binder 线程替身：裸 pthread（模拟 TTS 回调线程）上完成被等任务。
static void* g_d75_binder_awaited;
static volatile int g_d75_binder_done;

static void* d75_helper_binder_complete(void* arg) {
  (void)arg;
  td_task_complete(g_d75_binder_awaited);
  g_d75_binder_done = 1;
  return NULL;
}

// post 计数替身：只计调用次数并记录每次入参与调用线程，不真 post。
// 调用在测试主线串行等待的前提下发生（每次完成都等到对方线程落旗
// 才继续），故计数自增不另加锁（与 c6 的单字标志同款，见 D-60）。
static int g_d75_stub_calls;
static void* g_d75_stub_env[4];
static void* g_d75_stub_handler[4];
static void* g_d75_stub_mid[4];
static void* g_d75_stub_runnable[4];
static pthread_t g_d75_stub_thread[4];

static int d75_post_stub(void* env, void* handler, void* post_mid,
                         void* runnable) {
  int i = g_d75_stub_calls++;
  if (i < 4) {
    g_d75_stub_env[i] = env;
    g_d75_stub_handler[i] = handler;
    g_d75_stub_mid[i] = post_mid;
    g_d75_stub_runnable[i] = runnable;
    g_d75_stub_thread[i] = pthread_self();
  }
  return 1;
}

static void test_ui_wake_d75_h2(void) {
  // §A：fake JVM + td_activity_init 建 Handler（H1），主线程即 UI 线程。
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  td_test_reset_tasks();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  g_get_env_detach_nonmain = 1;  // 非主线程 GetEnv 报 -2 → attach（R-D75-1）
  g_call_boolean_ret = 1;
  g_call_boolean_count = 0;
  g_d75_wait_runs = 0;
  g_d75_wait_result = 0;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST) != NULL);
  CHECK(td_activity_jobject() != NULL);

  // §B-1：UI 线程完成 → post 一次（真 JNI 路径）。
  void* b1 = d75_make_awaited();
  void* w1 = d75_make_ui_waiter(b1);
  CHECK(td_task_home_sched(w1) == 0);
  CHECK(g_d75_wait_runs == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_complete(b1);  // 主线程（UI 线程）完成
  CHECK(g_call_boolean_count == 1);
  CHECK(g_call_boolean_arg == td_activity_jobject());
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 1);  // 只入队唤醒，未执行恢复段
  // H3：合并协议下连续入队只 post 一次——§B 每次完成前先排空，
  // 故三线程的 post 各计一次（连续入队不重复 post 见 H3 §1）。
  td_task_drain_ui_resumes();
  CHECK(g_d75_wait_runs == 2);
  CHECK(td_task_ui_queue_depth() == 0);

  // §B-2：池线程完成 → post 一次；池线程首次调 JNI 即 attach。
  void* b2 = d75_make_awaited();
  void* w2 = d75_make_ui_waiter(b2);
  CHECK(td_task_home_sched(w2) == 0);
  void* trig = d75_make_awaited();
  g_d75_pool_trigger = trig;
  g_d75_pool_awaited = b2;
  g_d75_pool_created = 0;
  g_d75_pool_resumed = 0;
  pthread_t helper;
  CHECK(pthread_create(&helper, NULL, d75_helper_create_pool_completer,
                       NULL) == 0);
  c6_wait_flag(&g_d75_pool_created, 5000);
  CHECK(g_d75_pool_created == 1);
  CHECK(td_task_home_sched(g_d75_pool_outer) >= 1);
  CHECK(td_task_home_sched(g_d75_pool_outer) <= td_task_pool_size());
  int attach_before = g_attach_count;
  td_task_complete(trig);  // 主线程完成触发 → 外层任务在池线程上恢复
  c6_wait_flag(&g_d75_pool_resumed, 5000);
  CHECK(g_d75_pool_resumed == 1);
  pthread_join(helper, NULL);
  CHECK(!pthread_equal(g_d75_pool_thread, pthread_self()));
  CHECK(!pthread_equal(g_d75_pool_thread, g_d75_pool_helper_thread));
  CHECK(g_attach_count - attach_before == 1);
  CHECK(g_call_boolean_count == 2);
  CHECK(g_call_boolean_arg == td_activity_jobject());
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 3);  // w2 登记；§B-1 的等待者已排空
  td_task_drain_ui_resumes();   // H3：下次完成前先排空（见 §B-1）
  CHECK(g_d75_wait_runs == 4);
  CHECK(td_task_ui_queue_depth() == 0);

  // §B-3：Binder 线程完成 → post 一次；同样首次调 JNI 即 attach。
  void* b3 = d75_make_awaited();
  void* w3 = d75_make_ui_waiter(b3);
  CHECK(td_task_home_sched(w3) == 0);
  g_d75_binder_awaited = b3;
  g_d75_binder_done = 0;
  int attach_before3 = g_attach_count;
  pthread_t binder;
  CHECK(pthread_create(&binder, NULL, d75_helper_binder_complete, NULL) ==
        0);
  pthread_join(binder, NULL);
  CHECK(g_d75_binder_done == 1);
  CHECK(g_attach_count - attach_before3 == 1);
  CHECK(g_call_boolean_count == 3);
  CHECK(g_call_boolean_arg == td_activity_jobject());
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 5);  // w3 登记；w1/w2 已在上两步排空
  // post 只唤醒、不执行恢复段：显式排空后 w3 跑一次（w1/w2 已跑过）。
  td_task_drain_ui_resumes();
  CHECK(g_d75_wait_runs == 6);
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);

  // §C：Handler 未建 → 走旧路（eventfd 回退；宿主上无操作），不 post。
  // 替身已装上：wake 一次也没调它，即证明旧路不经过 post 调用点。
  td_test_reset_tasks();
  td_test_reset_jni();  // 忘 VM/缓存/Handler；替身复位回真 post
  td_test_reset_activity();
  g_d75_stub_calls = 0;
  td_test_set_ui_post_fn(d75_post_stub);
  void* b0 = d75_make_awaited();
  void* w0 = d75_make_ui_waiter(b0);  // 主线程首个创建即成 UI 线程
  CHECK(td_task_home_sched(w0) == 0);
  CHECK(g_d75_wait_runs == 7);
  g_d75_binder_awaited = b0;
  g_d75_binder_done = 0;
  pthread_t binder0;
  CHECK(pthread_create(&binder0, NULL, d75_helper_binder_complete, NULL) ==
        0);
  pthread_join(binder0, NULL);
  CHECK(g_d75_binder_done == 1);
  CHECK(g_d75_stub_calls == 0);
  CHECK(td_task_ui_queue_depth() == 1);  // 旧路：只入队
  CHECK(g_d75_wait_runs == 7);
  td_task_drain_ui_resumes();
  CHECK(g_d75_wait_runs == 8);
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);

  // §D：post 测试替身——三线程各 post 一次，逐次核对入参；替身只
  // 计数、不真 post，drain 仍由测试显式调。先重建 §A 的 fake JVM
  // + Handler（§C 的复位已清掉它们）。与 §B 同款：每次完成前先
  // 排空（H3 合并协议下连续入队只 post 一次，见 H3 §1）。
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  td_test_reset_tasks();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() != NULL);
  g_d75_stub_calls = 0;
  td_test_set_ui_post_fn(d75_post_stub);
  // §D-1：UI 线程。
  void* d1 = d75_make_awaited();
  void* dw1 = d75_make_ui_waiter(d1);
  CHECK(td_task_home_sched(dw1) == 0);
  td_task_complete(d1);
  CHECK(g_d75_stub_calls == 1);
  CHECK(g_d75_stub_env[0] != NULL);
  CHECK(g_d75_stub_handler[0] == td_ui_handler());
  CHECK(g_d75_stub_mid[0] ==
        td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST));
  CHECK(g_d75_stub_runnable[0] == td_activity_jobject());
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 9);
  td_task_drain_ui_resumes();  // H3：下次完成前先排空（见 §B-1）
  CHECK(g_d75_wait_runs == 10);
  CHECK(td_task_ui_queue_depth() == 0);
  // §D-2：池线程。
  void* d2 = d75_make_awaited();
  void* dw2 = d75_make_ui_waiter(d2);
  CHECK(td_task_home_sched(dw2) == 0);
  void* trig2 = d75_make_awaited();
  g_d75_pool_trigger = trig2;
  g_d75_pool_awaited = d2;
  g_d75_pool_created = 0;
  g_d75_pool_resumed = 0;
  pthread_t helper2;
  CHECK(pthread_create(&helper2, NULL, d75_helper_create_pool_completer,
                       NULL) == 0);
  c6_wait_flag(&g_d75_pool_created, 5000);
  CHECK(g_d75_pool_created == 1);
  td_task_complete(trig2);
  c6_wait_flag(&g_d75_pool_resumed, 5000);
  CHECK(g_d75_pool_resumed == 1);
  pthread_join(helper2, NULL);
  CHECK(g_d75_stub_calls == 2);
  CHECK(g_d75_stub_env[1] != NULL);
  CHECK(g_d75_stub_handler[1] == td_ui_handler());
  CHECK(g_d75_stub_mid[1] ==
        td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST));
  CHECK(g_d75_stub_runnable[1] == td_activity_jobject());
  CHECK(!pthread_equal(g_d75_stub_thread[0], g_d75_stub_thread[1]));
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 11);  // dw2 登记；dw1 已排空
  td_task_drain_ui_resumes();    // H3：下次完成前先排空（见 §B-1）
  CHECK(g_d75_wait_runs == 12);
  CHECK(td_task_ui_queue_depth() == 0);
  // §D-3：Binder 线程；三线程各不相同。
  void* d3 = d75_make_awaited();
  void* dw3 = d75_make_ui_waiter(d3);
  CHECK(td_task_home_sched(dw3) == 0);
  g_d75_binder_awaited = d3;
  g_d75_binder_done = 0;
  pthread_t binder3;
  CHECK(pthread_create(&binder3, NULL, d75_helper_binder_complete, NULL) ==
        0);
  pthread_join(binder3, NULL);
  CHECK(g_d75_binder_done == 1);
  CHECK(g_d75_stub_calls == 3);
  CHECK(g_d75_stub_env[2] != NULL);
  CHECK(g_d75_stub_handler[2] == td_ui_handler());
  CHECK(g_d75_stub_mid[2] ==
        td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST));
  CHECK(g_d75_stub_runnable[2] == td_activity_jobject());
  CHECK(!pthread_equal(g_d75_stub_thread[0], g_d75_stub_thread[2]));
  CHECK(!pthread_equal(g_d75_stub_thread[1], g_d75_stub_thread[2]));
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 13);  // dw3 登记；dw2 已排空
  // 替身不真 post：dw3 仍在队里（dw1/dw2 已在上两步排空），显式排空才跑。
  td_task_drain_ui_resumes();
  CHECK(g_d75_wait_runs == 14);
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);
  td_test_set_ui_post_fn(NULL);  // 替身卸掉，恢复真 post

  // §E-1：post 返假 → 本次唤醒丢失（队列留待排空点），不 panic。
  g_call_boolean_ret = 0;
  g_call_boolean_count = 0;
  void* b4 = d75_make_awaited();
  void* w4 = d75_make_ui_waiter(b4);
  CHECK(td_task_home_sched(w4) == 0);
  CHECK(g_d75_wait_runs == 15);  // §B 6 + §C 2 + §D 6 + 段 0
  td_task_complete(b4);
  CHECK(g_call_boolean_count == 1);  // post 尝试过一次
  CHECK(td_task_ui_queue_depth() == 1);  // 唤醒丢失，恢复仍在队里
  CHECK(g_d75_wait_runs == 15);
  td_task_drain_ui_resumes();
  CHECK(g_d75_wait_runs == 16);
  CHECK(td_task_ui_queue_depth() == 0);

  // §E-2：post 抛异常 → 同款丢失；异常被清掉、sticky 码置 1。
  g_call_boolean_ret = 1;
  g_call_boolean_count = 0;
  void* b5 = d75_make_awaited();
  void* w5 = d75_make_ui_waiter(b5);
  CHECK(td_task_home_sched(w5) == 0);
  CHECK(g_d75_wait_runs == 17);  // 16 + 段 0
  g_exception_pending = 1;
  td_task_complete(b5);
  CHECK(g_call_boolean_count == 1);
  CHECK(g_exception_pending == 0);
  CHECK(td_last_jni_error() == 1);
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == 17);
  td_task_drain_ui_resumes();
  CHECK(g_d75_wait_runs == 18);
  CHECK(td_task_ui_queue_depth() == 0);
  td_set_last_jni_error(0);

  // §F：复位（替身/失败注入/attach 模式/异常标志全清，池停掉）。
  td_test_set_ui_post_fn(NULL);
  g_call_boolean_ret = 1;
  g_get_env_detach_nonmain = 0;
  g_exception_pending = 0;
  td_set_last_jni_error(0);
  g_find_class_fail_app_classes = 0;
  td_test_reset_tasks();
  td_test_reset_jni();
  td_test_reset_activity();
}

// D-75 H3: UI 恢复合并协议（设计 §6.3）+ td_on_ui_resume tick 日志
// （§6.5/§6.6）。§9 的 1–4 项 + R-D75-4：
//   §1 合并协议：空→非空 post 一次、连续入队不重复 post、排空后清
//     标志、下一次入队再 post（post 计数走 H2 的测试替身）。
//   §2 多线程丢唤醒（R-D75-2）：8 线程并发完成 200 个被等任务的同
//     时，主线程只在替身 post 后才排空一次；最终队列空且 200 个等
//     待者各恰好恢复一次（不多不少）。主线程不轮询排空——若协议丢
//     唤醒，post 停增而仍有等待者未恢复，10 秒限期到即失败。
//   §3 降级：Handler 未建时 wake 不 post、队列照常入队、显式排空取
//     走全部任务（旧行为复现）。
//   §4 tick 执行线程与站点日志：td_on_ui_resume 在主线程（= UI 线
//     程）上排空，恢复段内 td_task_on_ui_thread() 为真；排空 n>0 打
//     `task ui resume tick: drained <n>`，n==0 不打，普通 drain 不打。
//   §5 R-D75-4：恢复段内取消另一等待者——先排空的等待者取消后排的
//     等待者，drain 循环须正确处理（被取消者入口不重跑、终态为已取
//     消、队列排空）。
// 负面对照：§1 在修前形态（每入队都 post）下 stub 计数为 3 而非 1，
// §4 的 tick 行在修前形态（无 td_on_ui_resume 日志）下计数为 0——
// 均已在修前运行时上跑过（见 H3 回报的负面对照）。§2 是合并协议引
// 入的回归 guard：修前形态下每次入队都 post，它同样通过；它防的
// 是“标志修错丢唤醒”，不是“修前无 post”。
// 复用 H2 的 d75_* 助手（d75_make_awaited/d75_make_ui_waiter/
// d75_post_stub）与 fake JNI 建 Handler 的 §A 形态。
static int g_h3_stub_calls;

// §2 用 post 计数替身：多线程并发调，只计调用次数（原子自增），
// 不真 post；drain 的执行仍由主线程在 post 到达后调。
static int h3_post_stub(void* env, void* handler, void* post_mid,
                        void* runnable) {
  (void)env;
  (void)handler;
  (void)post_mid;
  (void)runnable;
  __atomic_add_fetch(&g_h3_stub_calls, 1, __ATOMIC_SEQ_CST);
  return 1;
}

#define H3_MT_THREADS 8
#define H3_MT_PER_THREAD 25
#define H3_MT_TOTAL (H3_MT_THREADS * H3_MT_PER_THREAD)  // 200

static void* g_h3_mt_awaited[H3_MT_TOTAL];

static void* h3_mt_producer(void* arg) {
  intptr_t base = (intptr_t)arg;
  for (int i = 0; i < H3_MT_PER_THREAD; ++i)
    td_task_complete(g_h3_mt_awaited[base + i]);
  return NULL;
}

// §4 用等待者入口：d75_entry_wait_int 同款，恢复段里多记一次
// td_task_on_ui_thread()（-1 = 恢复段未跑）。
static int g_h3_resume_on_ui = -1;

static void h3_entry_wait_int(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  void* awaited;
  memcpy(&awaited, (char*)frame + D75_FRAME_AWAITED, sizeof(awaited));
  ++g_d75_wait_runs;
  int64_t v = td_task_await_register(awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_h3_resume_on_ui = td_task_on_ui_thread();
  g_d75_wait_result = v;
  td_task_complete(self);
}

static void* h3_make_ui_waiter(void* awaited) {
  void* frame = c6_make_frame();
  memcpy((char*)frame + D75_FRAME_AWAITED, &awaited, sizeof(awaited));
  void* waiter = td_task_new(frame, h3_entry_wait_int);
  h3_entry_wait_int(frame);
  td_task_finish(waiter);
  return waiter;
}

// §5 R-D75-4 用取消者入口：恢复段里取消另一等待者
// （g_h3_cancel_target），再完成自己。
static void* g_h3_cancel_target;
static int g_h3_canceller_runs;

static void h3_entry_cancel_other(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  void* awaited;
  memcpy(&awaited, (char*)frame + D75_FRAME_AWAITED, sizeof(awaited));
  ++g_h3_canceller_runs;
  int64_t v = td_task_await_register(awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  // 恢复段内取消另一等待者：目标已入队在后、尚未取走；取消使其立
  // 即终态，drain 取到它时 run_entry 见终态即返回（C7-M 同款）。
  if (g_h3_cancel_target != NULL) td_task_cancel(g_h3_cancel_target);
  g_d75_wait_result = v;
  td_task_complete(self);
}

static void* h3_make_canceller(void* awaited) {
  void* frame = c6_make_frame();
  memcpy((char*)frame + D75_FRAME_AWAITED, &awaited, sizeof(awaited));
  void* waiter = td_task_new(frame, h3_entry_cancel_other);
  h3_entry_cancel_other(frame);
  td_task_finish(waiter);
  return waiter;
}

static void test_ui_wake_merge_d75_h3(void) {
  // §0：fake JVM + td_activity_init 建 Handler（H2 §A 形态）；主线程即 UI 线程。
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  td_test_reset_tasks();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  void* env = g_fake_jni_env_obj;
  g_get_env_detach_nonmain = 1;  // 非主线程 GetEnv 报 -2 → attach（R-D75-1）
  g_call_boolean_ret = 1;
  g_call_boolean_count = 0;
  g_d75_wait_runs = 0;
  g_d75_wait_result = 0;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() != NULL);

  // §1：合并协议——空→非空 post 一次，连续入队不重复 post，排空
  // 后清标志、下一次入队再 post。
  g_d75_stub_calls = 0;
  td_test_set_ui_post_fn(d75_post_stub);
  void* m1 = d75_make_awaited();
  void* mw1 = d75_make_ui_waiter(m1);
  CHECK(td_task_home_sched(mw1) == 0);
  int runs_base = g_d75_wait_runs;  // == 1（mw1 登记）
  td_task_complete(m1);
  CHECK(g_d75_stub_calls == 1);  // 空→非空：post 一次
  CHECK(g_d75_stub_handler[0] == td_ui_handler());
  CHECK(g_d75_stub_mid[0] ==
        td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST));
  CHECK(g_d75_stub_runnable[0] == td_activity_jobject());
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_d75_wait_runs == runs_base);  // 只入队唤醒，未执行恢复段
  // 连续入队两批：不再 post（已有待唤醒在途）。
  void* m2 = d75_make_awaited();
  void* mw2 = d75_make_ui_waiter(m2);
  CHECK(td_task_home_sched(mw2) == 0);
  void* m3 = d75_make_awaited();
  void* mw3 = d75_make_ui_waiter(m3);
  CHECK(td_task_home_sched(mw3) == 0);
  td_task_complete(m2);
  td_task_complete(m3);
  CHECK(g_d75_stub_calls == 1);
  CHECK(td_task_ui_queue_depth() == 3);
  CHECK(g_d75_wait_runs == runs_base + 2);  // 两次登记
  // 排空：三等待者各跑一次，标志清 0（drain 返回取走节点数）。
  CHECK(td_task_drain_ui_resumes() == 3);
  CHECK(g_d75_wait_runs == runs_base + 5);  // 3 登记 + 3 恢复
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);
  CHECK(g_d75_stub_calls == 1);  // 排空本身不 post
  // 排空后清标志：下一次入队再 post。
  void* m4 = d75_make_awaited();
  void* mw4 = d75_make_ui_waiter(m4);
  CHECK(td_task_home_sched(mw4) == 0);
  td_task_complete(m4);
  CHECK(g_d75_stub_calls == 2);
  CHECK(g_d75_stub_handler[1] == td_ui_handler());
  CHECK(g_d75_stub_mid[1] ==
        td_jni_cached_method(TD_JNI_CACHE_HANDLER_POST));
  CHECK(g_d75_stub_runnable[1] == td_activity_jobject());
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(td_task_drain_ui_resumes() == 1);
  CHECK(g_d75_wait_runs == runs_base + 7);  // 4 登记 + 4 恢复
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);

  // §2：多线程丢唤醒（R-D75-2）——8 线程并发完成 200 个被等任务，
  // 主线程只在替身 post 后才排空一次；最终队列空且 200 个等待者各
  // 恰好恢复一次（不多不少）。
  td_test_reset_tasks();
  g_h3_stub_calls = 0;
  td_test_set_ui_post_fn(h3_post_stub);
  for (int i = 0; i < H3_MT_TOTAL; ++i) {
    g_h3_mt_awaited[i] = d75_make_awaited();
    (void)d75_make_ui_waiter(g_h3_mt_awaited[i]);
  }
  int mt_base = g_d75_wait_runs;  // 含 200 次登记
  pthread_t producers[H3_MT_THREADS];
  for (int k = 0; k < H3_MT_THREADS; ++k)
    CHECK(pthread_create(&producers[k], NULL, h3_mt_producer,
                         (void*)(intptr_t)(k * H3_MT_PER_THREAD)) == 0);
  int posts_consumed = 0;
  int waited_ms = 0;
  while (g_d75_wait_runs < mt_base + H3_MT_TOTAL) {
    int calls = __atomic_load_n(&g_h3_stub_calls, __ATOMIC_SEQ_CST);
    if (calls > posts_consumed) {
      posts_consumed = calls;
      td_task_drain_ui_resumes();
    } else {
      if (waited_ms >= 10000) break;  // 丢唤醒：post 停增，限期到即失败
      usleep(1000);
      ++waited_ms;
    }
  }
  for (int k = 0; k < H3_MT_THREADS; ++k) pthread_join(producers[k], NULL);
  CHECK(g_d75_wait_runs == mt_base + H3_MT_TOTAL);  // 200 个各恰好恢复一次
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);
  CHECK(g_h3_stub_calls >= 1);            // 至少 post 过一次
  CHECK(g_h3_stub_calls <= H3_MT_TOTAL);  // 合并：post 数不超过入队数
  td_task_drain_ui_resumes();  // 清理（失败时也不留残队给下节）
  td_test_reset_tasks();

  // §3：降级——Handler 未建时 wake 不 post、队列照常入队、显式排空
  // 取走全部任务（旧行为复现；H2 §C 的三等待者版，H3 补“连续入队
  // 仍不 post + 排空后下一次入队仍不 post”）。
  td_test_reset_jni();  // 忘 VM/缓存/Handler；替身复位回真 post
  td_test_reset_activity();
  g_d75_stub_calls = 0;
  td_test_set_ui_post_fn(d75_post_stub);
  int dg_base = g_d75_wait_runs;
  void* g1 = d75_make_awaited();
  void* gw1 = d75_make_ui_waiter(g1);
  void* g2 = d75_make_awaited();
  void* gw2 = d75_make_ui_waiter(g2);
  CHECK(td_task_home_sched(gw2) == 0);
  void* g3 = d75_make_awaited();
  void* gw3 = d75_make_ui_waiter(g3);
  CHECK(td_task_home_sched(gw3) == 0);
  CHECK(td_task_home_sched(gw1) == 0);
  td_task_complete(g1);
  td_task_complete(g2);
  td_task_complete(g3);
  CHECK(g_d75_stub_calls == 0);  // 无 Handler：一次 post 也没有
  CHECK(td_task_ui_queue_depth() == 3);
  CHECK(g_d75_wait_runs == dg_base + 3);  // 三次登记
  CHECK(td_task_drain_ui_resumes() == 3);
  CHECK(g_d75_wait_runs == dg_base + 6);
  CHECK(g_d75_wait_result == 7);
  CHECK(td_task_ui_queue_depth() == 0);
  // 排空后下一次入队仍不 post（旧路每次入队都走 wake，但无 Handler
  // 也无 eventfd，宿主上仍是无操作）。
  void* g4 = d75_make_awaited();
  void* gw4 = d75_make_ui_waiter(g4);
  CHECK(td_task_home_sched(gw4) == 0);
  td_task_complete(g4);
  CHECK(g_d75_stub_calls == 0);
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(td_task_drain_ui_resumes() == 1);
  CHECK(g_d75_wait_runs == dg_base + 8);
  CHECK(td_task_ui_queue_depth() == 0);

  // §4：tick 执行线程与站点日志——td_on_ui_resume 在主线程（= UI
  // 线程）上排空，恢复段内 td_task_on_ui_thread() 为真；排空 n>0
  // 打 `task ui resume tick: drained <n>`，n==0 不打，普通 drain 不打。
  // 先重建 §0 的 fake JVM + Handler（§3 的复位已清掉它们）；替身
  // 已卸（复位回真 post），本节走真 JNI post 路径。
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_receiver();
  td_test_reset_activity();
  td_test_reset_tasks();
  g_exception_pending = 0;
  g_find_class_fail_app_classes = 1;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_ui_handler() != NULL);
  int tick_before = count_log_occurrences("task ui resume tick: drained ");
  CHECK(tick_before == 0);  // 本测试前无人调过 tick 入口
  // 空队 tick：n==0 不打行。
  td_on_ui_resume();
  CHECK(count_log_occurrences("task ui resume tick: drained ") ==
        tick_before);
  // 一等待者入队后 tick：排空 1 个，打一行，恢复段在 UI 线程上。
  void* t1 = d75_make_awaited();
  void* tw1 = h3_make_ui_waiter(t1);
  CHECK(td_task_home_sched(tw1) == 0);
  g_h3_resume_on_ui = -1;
  td_task_complete(t1);
  CHECK(td_task_ui_queue_depth() == 1);
  td_on_ui_resume();  // 主线程模拟 Handler tick（run() 调 native 的宿主版）
  CHECK(g_h3_resume_on_ui == 1);  // 恢复段在 UI 线程上执行
  CHECK(td_task_ui_queue_depth() == 0);
  CHECK(count_log_occurrences("task ui resume tick: drained 1") ==
        tick_before + 1);
  // 普通 drain 不打 tick 行（旧的 5 处同步排空点同款）。
  void* t2 = d75_make_awaited();
  void* tw2 = h3_make_ui_waiter(t2);
  CHECK(td_task_home_sched(tw2) == 0);
  td_task_complete(t2);
  CHECK(td_task_drain_ui_resumes() == 1);
  CHECK(count_log_occurrences("task ui resume tick: drained ") ==
        tick_before + 1);

  // §5 R-D75-4：恢复段内取消另一等待者——先排空的等待者取消后排的
  // 等待者，drain 循环须正确处理（被取消者入口不重跑、终态为已取
  // 消、队列排空、tick 行计 drained 2）。
  int tick_before5 =
      count_log_occurrences("task ui resume tick: drained ");
  int drained2_before =
      count_log_occurrences("task ui resume tick: drained 2");
  g_h3_canceller_runs = 0;
  g_h3_cancel_target = NULL;
  void* c1 = d75_make_awaited();
  void* cw1 = h3_make_canceller(c1);  // 先入队：恢复段里取消 cw2
  CHECK(g_h3_canceller_runs == 1);    // 取消者登记段跑过一次
  void* c2 = d75_make_awaited();
  void* cw2 = d75_make_ui_waiter(c2);  // 后入队：被取消者
  g_h3_cancel_target = cw2;
  int vic_base = g_d75_wait_runs;  // cw2 登记已计 1 次
  td_task_complete(c1);  // cw1 恢复入队（post 一次）
  td_task_complete(c2);  // cw2 恢复入队（合并，不再 post）
  CHECK(td_task_ui_queue_depth() == 2);
  td_on_ui_resume();  // tick 排空：cw1 先跑、取消 cw2，再取 cw2 见终态
  CHECK(g_h3_canceller_runs == 2);     // 取消者登记 + 恢复各一次
  CHECK(g_d75_wait_runs == vic_base);  // 被取消者入口不重跑
  CHECK(td_task_state(cw1) == TD_TASK_STATE_OK);
  CHECK(td_task_state(cw2) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(cw2) == TD_TASK_CANCELLED);
  CHECK(td_task_ui_queue_depth() == 0);
  CHECK(count_log_occurrences("task ui resume tick: drained 2") ==
        drained2_before + 1);
  CHECK(count_log_occurrences("task ui resume tick: drained ") ==
        tick_before5 + 1);

  // §6：复位（替身/失败注入/attach 模式/异常标志全清，池停掉）。
  td_test_set_ui_post_fn(NULL);
  g_call_boolean_ret = 1;
  g_get_env_detach_nonmain = 0;
  g_exception_pending = 0;
  td_set_last_jni_error(0);
  g_find_class_fail_app_classes = 0;
  td_test_reset_tasks();
  td_test_reset_jni();
  td_test_reset_activity();
}

// C7：长段探针（运行中取消，场景 N）：睡 200ms 模拟长段，睡醒后见
// 取消标志即返回（不完成任务）。g_c7_long_reached 置位表示段跑到了
// 检查点（未被中途打断）；取消只置标志，不中断段的执行。
static int g_c7_long_reached;
static void c7_entry_long_segment(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  usleep(200000);
  g_c7_long_reached = 1;
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  td_task_complete(self);
}

static void* c7_helper_run_entry(void* arg) {
  c7_entry_long_segment((void*)arg);
  return NULL;
}

// 第 4 阶段 C7：取消与错误传播（设计稿 §5；S4-C1 (a1)+(b1)+(c1)、
// S4-C2 (a1)+(b1)）。场景 J–M 只用 UI 归属任务（主线程创建、显式
// 排空恢复队列），不依赖工作池；场景 N 用裸线程跑长段入口。C6 已
// 覆盖快路径（登记时直接传播：场景 C/D）与挂起中取消（F）、运行中
// 取消的帧安全（I）；此处覆盖慢速路径（挂起后才失败/取消）与取消
// 优先、陈旧恢复、运行中段跑完才停。
static void test_coro_cancel_error_c7(void) {
  static TdString c7_err_msg = {NULL, 12, "演示错误"};

  // J. 慢速路径错误传播：等待者挂起后，被等任务才失败 42 → 等待者
  //    以同一错误码/信息失败，`等待` 后代码不执行（g_c6_wait_result
  //    仍为 0——入口在登记后查帧标志即返回）。
  void* jaframe = c6_make_frame();
  void* ja = td_task_new(jaframe, c6_entry_noop);
  g_c6_awaited = ja;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* jwframe = c6_make_frame();
  void* jw = td_task_new(jwframe, c6_entry_wait_int);
  c6_entry_wait_int(jwframe);  // 登记，挂起
  CHECK(g_c6_wait_runs == 1);
  CHECK(td_task_is_done(jw) == 0);
  td_task_finish(jw);  // 挂起，置 suspended（D-62）
  td_task_fail(ja, 42, &c7_err_msg);
  CHECK(td_task_state(ja) == TD_TASK_STATE_FAILED);
  // 恢复只入队、未内联执行。
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(g_c6_wait_result == 0);  // `等待` 后代码未执行
  CHECK(td_task_is_done(jw) == 1);
  CHECK(td_task_state(jw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(jw) == 42);
  CHECK(td_task_error_message(jw) == &c7_err_msg);
  // 已失败任务上取消返假（S4-C1 (b1)），终态不变。
  CHECK(td_task_cancel(jw) == 0);
  CHECK(td_task_state(jw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(jw) == 42);
  td_task_finish(jw);

  // K. 慢速路径取消传播：等待者挂起后，被等任务才被取消 → 等待者
  //    以已取消完成（取消码 -1），`等待` 后代码不执行。
  void* kaframe = c6_make_frame();
  void* ka = td_task_new(kaframe, c6_entry_noop);
  g_c6_awaited = ka;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* kwframe = c6_make_frame();
  void* kw = td_task_new(kwframe, c6_entry_wait_int);
  c6_entry_wait_int(kwframe);  // 登记，挂起
  td_task_finish(kw);
  CHECK(td_task_cancel(ka) == 1);
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(g_c6_wait_result == 0);
  CHECK(td_task_state(kw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(kw) == TD_TASK_CANCELLED);
  CHECK(td_task_cancel(kw) == 0);  // 重复取消返假（S4-C1 (c1)）
  td_task_finish(kw);

  // L. 取消优先于失败（S4-C2 (a1)）：等待者先被取消（已取消完成），
  //    再失败被等任务 → 等待者仍为已取消（取消码 -1），不转为失败；
  //    且不再有恢复投递。
  void* laframe = c6_make_frame();
  void* la = td_task_new(laframe, c6_entry_noop);
  g_c6_awaited = la;
  g_c6_wait_runs = 0;
  void* lwframe = c6_make_frame();
  void* lw = td_task_new(lwframe, c6_entry_wait_int);
  c6_entry_wait_int(lwframe);  // 登记，挂起
  td_task_finish(lw);
  CHECK(td_task_cancel(lw) == 1);
  CHECK(td_task_state(lw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(lw) == TD_TASK_CANCELLED);
  td_task_fail(la, 42, &c7_err_msg);  // 被等任务随后失败
  CHECK(td_task_state(la) == TD_TASK_STATE_FAILED);
  CHECK(td_task_ui_queue_depth() == 0);  // 已摘掉，无恢复投递
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 1);  // 入口不重跑
  CHECK(td_task_state(lw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(lw) == TD_TASK_CANCELLED);
  td_task_finish(lw);

  // M. 陈旧恢复：被等任务完成、恢复已入队后才取消等待者 → 取消
  //    成功，排空时入口不重跑（不崩、不取已释放的帧）。
  void* maframe = c6_make_frame();
  void* ma = td_task_new(maframe, c6_entry_noop);
  int64_t m7 = 7;
  memcpy((char*)maframe + TD_TASK_FRAME_RESULT, &m7, 8);
  g_c6_awaited = ma;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* mwframe = c6_make_frame();
  void* mw = td_task_new(mwframe, c6_entry_wait_int);
  c6_entry_wait_int(mwframe);  // 登记，挂起
  td_task_finish(mw);
  td_task_complete(ma);
  CHECK(td_task_ui_queue_depth() == 1);  // 恢复已入队
  CHECK(td_task_cancel(mw) == 1);        // 入队后取消
  CHECK(td_task_state(mw) == TD_TASK_STATE_CANCELLED);
  td_task_drain_ui_resumes();  // 陈旧投递：run_entry 见终态即返回
  CHECK(g_c6_wait_runs == 1);
  CHECK(g_c6_wait_result == 0);
  CHECK(td_task_state(mw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(mw);

  // N. 运行中段不受取消影响（跑完当前段才停）：长段入口在另一线程
  //    上睡 200ms，主线在段执行中取消（返 1）；段睡满后见标志返回，
  //    不完成任务（仍为已取消），且段确实跑到了检查点。
  void* nframe = c6_make_frame();
  void* nt = td_task_new(nframe, c7_entry_long_segment);
  g_c7_long_reached = 0;
  struct timespec n_start, n_end;
  clock_gettime(CLOCK_MONOTONIC, &n_start);
  pthread_t nth;
  CHECK(pthread_create(&nth, NULL, c7_helper_run_entry, nframe) == 0);
  usleep(50000);  // 段睡眠中（运行中）取消
  CHECK(td_task_cancel(nt) == 1);
  CHECK(td_task_state(nt) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(nt) == TD_TASK_CANCELLED);
  pthread_join(nth, NULL);
  clock_gettime(CLOCK_MONOTONIC, &n_end);
  int64_t n_elapsed_ms = (n_end.tv_sec - n_start.tv_sec) * 1000 +
                         (n_end.tv_nsec - n_start.tv_nsec) / 1000000;
  CHECK(n_elapsed_ms >= 150);  // 段睡满 200ms，未被中途打断
  CHECK(g_c7_long_reached == 1);  // 段跑到了检查点
  CHECK(td_task_state(nt) == TD_TASK_STATE_CANCELLED);  // 未完成
  td_task_finish(nt);  // 终态：释放帧

  td_test_reset_tasks();
}

// D-INT-103：== on 文本 is content equality (td_string_eq), not a
// pointer compare. Two TdString objects with identical contents but
// different allocations must compare equal; the old generic IrOp::Eq
// pointer compare returned false for them (V-C4's
// `任务.错误信息 == "演示错误"` could never pass).
static void test_string_eq_dint103(void) {
  static TdString a = {NULL, 12, "演示错误"};
  static TdString b = {NULL, 12, "演示错误"};
  static TdString c = {NULL, 15, "演示错误！"};
  static TdString d = {NULL, 6, "演示"};
  static TdString e = {NULL, 0, ""};
  CHECK(td_string_eq(&a, &b) == 1);  // same content, different objects
  CHECK(td_string_eq(&a, &a) == 1);  // same object
  CHECK(td_string_eq(&a, &c) == 0);  // different content, same prefix
  CHECK(td_string_eq(&a, &d) == 0);  // different length
  CHECK(td_string_eq(&a, NULL) == 0);  // NULL is empty, a is not
  CHECK(td_string_eq(NULL, NULL) == 1);  // both empty
  CHECK(td_string_eq(NULL, &e) == 1);  // NULL vs empty string
  CHECK(td_string_eq(&a, &e) == 0);
}
// (a1)+(b1)；契约见 DEVIATIONS.md D-66）。组键用静态地址充当 Tie
// 任务组 对象指针（运行时只比较、不解引用）。场景只用 UI 归属任务
// （主线程创建、显式排空恢复队列），不依赖工作池；D2 用裸线程跑
// 长段入口（复用 C7 探针）。
static char c8_group_a, c8_group_b, c8_group_b2, c8_group_c, c8_group_d,
    c8_group_d2, c8_group_e, c8_group_e2, c8_group_e3, c8_group_e4,
    c8_group_f, c8_group_f2, c8_group_g, c8_group_h, c8_group_never;

static void test_coro_task_group_c8(void) {
  static TdString c8_err_42 = {NULL, 12, "演示错误"};
  static TdString c8_err_77 = {NULL, 12, "第二错误"};

  // A. 组等待全部成功：两成员都完成才恢复等待者。
  void* am1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* am2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_a, am1);
  td_task_group_start(&c8_group_a, am2);
  void* aall = td_task_group_all_done(&c8_group_a);
  CHECK(td_task_is_done(aall) == 0);
  g_c6_awaited = aall;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* awframe = c6_make_frame();
  void* aw = td_task_new(awframe, c6_entry_wait_int);
  c6_entry_wait_int(awframe);  // 登记，挂起
  td_task_finish(aw);
  CHECK(td_task_is_done(aw) == 0);
  td_task_complete(am1);
  CHECK(td_task_is_done(aall) == 0);  // 还有 am2 未完成
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_complete(am2);
  CHECK(td_task_state(aall) == TD_TASK_STATE_OK);
  CHECK(td_task_is_done(aall) == 1);
  CHECK(td_task_ui_queue_depth() == 1);  // 等待者恢复已入队
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(td_task_state(aw) == TD_TASK_STATE_OK);
  td_task_finish(aw);

  // G. 两次 全部完成 各得一个任务，都按同一结果完成。
  void* gm1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* gm2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_g, gm1);
  td_task_group_start(&c8_group_g, gm2);
  void* gall1 = td_task_group_all_done(&c8_group_g);
  void* gall2 = td_task_group_all_done(&c8_group_g);
  CHECK(gall1 != NULL && gall2 != NULL && gall1 != gall2);
  CHECK(td_task_is_done(gall1) == 0 && td_task_is_done(gall2) == 0);
  td_task_complete(gm1);
  CHECK(td_task_is_done(gall1) == 0 && td_task_is_done(gall2) == 0);
  td_task_complete(gm2);
  CHECK(td_task_state(gall1) == TD_TASK_STATE_OK);
  CHECK(td_task_state(gall2) == TD_TASK_STATE_OK);

  // B1. 首个失败（按完成顺序第一个）：m1 先失败 42，m2 后失败 77
  //     → 等待者以 42/“演示错误”失败。
  void* b1m1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* b1m2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_b, b1m1);
  td_task_group_start(&c8_group_b, b1m2);
  void* b1all = td_task_group_all_done(&c8_group_b);
  g_c6_awaited = b1all;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* b1wframe = c6_make_frame();
  void* b1w = td_task_new(b1wframe, c6_entry_wait_int);
  c6_entry_wait_int(b1wframe);  // 登记，挂起
  td_task_finish(b1w);
  td_task_fail(b1m1, 42, &c8_err_42);
  CHECK(td_task_is_done(b1all) == 0);  // b1m2 未完成
  td_task_fail(b1m2, 77, &c8_err_77);
  CHECK(td_task_state(b1all) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(b1all) == 42);
  CHECK(td_task_error_message(b1all) == &c8_err_42);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(g_c6_wait_result == 0);  // `等待` 后代码未执行
  CHECK(td_task_state(b1w) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(b1w) == 42);
  CHECK(td_task_error_message(b1w) == &c8_err_42);
  td_task_finish(b1w);

  // B2. 完成顺序反过来：m2 先失败 77，m1 后失败 42 → 以 77 失败。
  void* b2m1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* b2m2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_b2, b2m1);
  td_task_group_start(&c8_group_b2, b2m2);
  void* b2all = td_task_group_all_done(&c8_group_b2);
  td_task_fail(b2m2, 77, &c8_err_77);
  CHECK(td_task_is_done(b2all) == 0);
  td_task_fail(b2m1, 42, &c8_err_42);
  CHECK(td_task_state(b2all) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(b2all) == 77);
  CHECK(td_task_error_message(b2all) == &c8_err_77);

  // C. 成员取消 → 等待者以已取消完成（取消码 -1）。
  void* cm1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* cm2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_c, cm1);
  td_task_group_start(&c8_group_c, cm2);
  void* call = td_task_group_all_done(&c8_group_c);
  g_c6_awaited = call;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* cwframe = c6_make_frame();
  void* cw = td_task_new(cwframe, c6_entry_wait_int);
  c6_entry_wait_int(cwframe);  // 登记，挂起
  td_task_finish(cw);
  CHECK(td_task_cancel(cm1) == 1);
  CHECK(td_task_is_done(call) == 0);  // cm2 未完成
  td_task_complete(cm2);
  CHECK(td_task_state(call) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(call) == TD_TASK_CANCELLED);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(g_c6_wait_result == 0);
  CHECK(td_task_state(cw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(cw) == TD_TASK_CANCELLED);
  td_task_finish(cw);

  // D1. 取消全部只置标志即返回（S4-C12 (a1)）：挂起中的成员与
  //     全部完成任务在返回时已是已取消态，但等待者只入队、须排空
  //     （恢复点）才感知——排空前等待者未重跑。
  void* dm1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* dm2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_d, dm1);
  td_task_group_start(&c8_group_d, dm2);
  void* dall = td_task_group_all_done(&c8_group_d);
  g_c6_awaited = dall;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* dwframe = c6_make_frame();
  void* dw = td_task_new(dwframe, c6_entry_wait_int);
  c6_entry_wait_int(dwframe);  // 登记，挂起
  td_task_finish(dw);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_group_cancel_all(&c8_group_d);
  CHECK(td_task_state(dm1) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_state(dm2) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_state(dall) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(dall) == TD_TASK_CANCELLED);
  CHECK(td_task_ui_queue_depth() == 1);  // 等待者只入队，未重跑
  CHECK(g_c6_wait_runs == 1);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(td_task_state(dw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(dw) == TD_TASK_CANCELLED);
  td_task_finish(dw);

  // D2. 取消全部不等运行中段：长段入口在另一线程睡 200ms，
  //     取消全部立即返回（< 150ms），段睡满后才到检查点停。
  void* dnframe = c6_make_frame();
  void* dn = td_task_new(dnframe, c7_entry_long_segment);
  td_task_group_start(&c8_group_d2, dn);
  g_c7_long_reached = 0;
  pthread_t dnth;
  CHECK(pthread_create(&dnth, NULL, c7_helper_run_entry, dnframe) == 0);
  usleep(50000);  // 段睡眠中（运行中）取消
  struct timespec d_start, d_end;
  clock_gettime(CLOCK_MONOTONIC, &d_start);
  td_task_group_cancel_all(&c8_group_d2);
  clock_gettime(CLOCK_MONOTONIC, &d_end);
  int64_t d_cancel_ms = (d_end.tv_sec - d_start.tv_sec) * 1000 +
                        (d_end.tv_nsec - d_start.tv_nsec) / 1000000;
  CHECK(d_cancel_ms < 150);  // 取消全部不等长段跑完
  CHECK(td_task_state(dn) == TD_TASK_STATE_CANCELLED);
  CHECK(g_c7_long_reached == 0);  // 段尚未跑到检查点
  pthread_join(dnth, NULL);
  CHECK(g_c7_long_reached == 1);  // 段睡满后跑到检查点才停
  CHECK(td_task_state(dn) == TD_TASK_STATE_CANCELLED);
  td_task_finish(dn);

  // E1. 空组：全部完成 立即完成（等待它不挂起）。
  void* eall = td_task_group_all_done(&c8_group_e);
  CHECK(td_task_state(eall) == TD_TASK_STATE_OK);
  CHECK(td_task_is_done(eall) == 1);

  // E2. 组离开作用域任务继续运行：登记成员后丢掉组指针（局部变量
  //     置空，模拟 Tie 作用域退出——注册表不随作用域释放），成员
  //     仍能完成；事后用原指针取 全部完成，仍按成员结果完成。
  void* e2g = &c8_group_e2;
  void* e2m1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* e2m2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(e2g, e2m1);
  td_task_group_start(e2g, e2m2);
  void* e2holder = e2g;
  e2g = NULL;  // 离开作用域：组指针丢掉（注册表仍在）
  td_task_complete(e2m1);
  td_task_complete(e2m2);
  void* e2all = td_task_group_all_done(e2holder);
  CHECK(td_task_state(e2all) == TD_TASK_STATE_OK);

  // E3. 登记时已终态的成员：按登记顺序记首个结果。h1 先登记（42），
  //     h2 后登记（77，失败在先）→ 以登记顺序第一个 42 失败。
  void* e3m = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_complete(e3m);  // 注册前已完成
  td_task_group_start(&c8_group_e3, e3m);
  void* e3all = td_task_group_all_done(&c8_group_e3);
  CHECK(td_task_state(e3all) == TD_TASK_STATE_OK);
  void* e4m1 = td_task_new(c6_make_frame(), c6_entry_noop);
  void* e4m2 = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_fail(e4m2, 77, &c8_err_77);  // h2 先失败（但后登记）
  td_task_fail(e4m1, 42, &c8_err_42);
  td_task_group_start(&c8_group_e4, e4m1);
  td_task_group_start(&c8_group_e4, e4m2);
  void* e4all = td_task_group_all_done(&c8_group_e4);
  CHECK(td_task_state(e4all) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(e4all) == 42);
  CHECK(td_task_error_message(e4all) == &c8_err_42);

  // F. 重复/跨组登记与 NULL 防御：同组重复是无操作，跨组忽略；
  //    全部完成(NULL) 回 NULL，取消全部(NULL/空组) 是无操作。
  void* fm = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_f, fm);
  td_task_group_start(&c8_group_f, fm);   // 同组重复：无操作
  td_task_group_start(&c8_group_f2, fm);  // 跨组：忽略
  td_task_complete(fm);
  void* fall = td_task_group_all_done(&c8_group_f);
  CHECK(td_task_state(fall) == TD_TASK_STATE_OK);
  void* fall2 = td_task_group_all_done(&c8_group_f2);
  CHECK(td_task_state(fall2) == TD_TASK_STATE_OK);  // 空组（fm 未登记进来）
  td_task_group_start(NULL, fm);
  td_task_group_start(&c8_group_f, NULL);
  CHECK(td_task_group_all_done(NULL) == NULL);
  td_task_group_cancel_all(NULL);
  td_task_group_cancel_all(&c8_group_never);

  // H. 直接取消 全部完成 任务：等待者按取消传播；组随后完成时
  //    跳过已终态的待决任务，不崩。
  void* hm = td_task_new(c6_make_frame(), c6_entry_noop);
  td_task_group_start(&c8_group_h, hm);
  void* hall = td_task_group_all_done(&c8_group_h);
  g_c6_awaited = hall;
  g_c6_wait_result = 0;
  g_c6_wait_runs = 0;
  void* hwframe = c6_make_frame();
  void* hw = td_task_new(hwframe, c6_entry_wait_int);
  c6_entry_wait_int(hwframe);  // 登记，挂起
  td_task_finish(hw);
  CHECK(td_task_cancel(hall) == 1);
  CHECK(td_task_state(hall) == TD_TASK_STATE_CANCELLED);
  td_task_drain_ui_resumes();
  CHECK(g_c6_wait_runs == 2);
  CHECK(td_task_state(hw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(hw) == TD_TASK_CANCELLED);
  td_task_finish(hw);
  td_task_complete(hm);  // 组完成时跳过已终态的 hall，不崩
  CHECK(td_task_state(hall) == TD_TASK_STATE_CANCELLED);

  td_test_reset_tasks();
}

// 第 4 阶段 C9：平台任务形态——权限（设计稿 §8.2、§9.2；决策
// S4-C5 (a)、S4-C6 (a)；契约见 DEVIATIONS.md D-69–D-71）。场景只用
// UI 归属任务（主线程创建、显式排空恢复队列），不依赖工作池；回调
// 线程 ≠ 执行线程场景用裸 pthread 调分发器。
static void* g_c9_awaited;
static void* g_c9_wait_result;
static int g_c9_wait_runs;
static pthread_t g_c9_wait_thread;
static int g_c9_dispatch_done;
static int32_t g_c9_dispatch_on_ui;

// 指针值等待者（与 c6_entry_wait_int 同款，只把结果位当指针存下）。
static void c9_entry_wait_ptr(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  ++g_c9_wait_runs;
  g_c9_wait_thread = pthread_self();
  int64_t v = td_task_await_register(g_c9_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_c9_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_c9_wait_result = (void*)(intptr_t)v;
  td_task_complete(self);
}

// 挂起一个指针值等待者（主线程创建、UI 归属），返回等待者任务。
static void* c9_suspend_ptr_waiter(void* awaited) {
  g_c9_awaited = awaited;
  g_c9_wait_result = NULL;
  g_c9_wait_runs = 0;
  void* frame = c6_make_frame();
  void* w = td_task_new(frame, c9_entry_wait_ptr);
  c9_entry_wait_ptr(frame);  // 登记，挂起
  td_task_finish(w);
  return w;
}

static int c9_result_byte(void* result, int off) {
  return result != NULL ? (int)((char*)result)[off] : -1;
}

static void* c9_helper_dispatch(void* arg) {
  (void)arg;
  g_c9_dispatch_on_ui = td_task_on_ui_thread();
  td_task_dispatch_permission_result(9001, 1, 0);
  g_c9_dispatch_done = 1;
  return NULL;
}

static void test_coro_permission_task_c9(void) {
  td_test_reset_tasks();
  static char h1_obj;
  void* h1 = &h1_obj;
  void* env = g_fake_jni_env_obj;
  TdString perm = make_td_string("android.permission.CAMERA");
  TdString cls = make_class_name("示例.应用.主窗口");

  // A. 登记表：注册/查/摘、重复拒绝（不覆盖）、查不到返 NULL、满拒。
  void* ra = td_task_new_platform();
  void* rb = td_task_new_platform();
  CHECK(td_task_registry_register(100, ra) == 1);
  CHECK(td_task_registry_lookup(100) == ra);
  CHECK(td_task_registry_register(100, rb) == 0);  // 重复，不覆盖
  CHECK(td_task_registry_lookup(100) == ra);
  CHECK(td_task_registry_lookup(999) == NULL);
  td_task_registry_remove(100);
  CHECK(td_task_registry_lookup(100) == NULL);
  td_task_registry_remove(100);  // 未登记时无操作，不崩
  void* fill[32];
  for (int i = 0; i < 32; ++i) {
    fill[i] = td_task_new_platform();
    CHECK(td_task_registry_register(1000 + i, fill[i]) == 1);
  }
  void* extra = td_task_new_platform();
  CHECK(td_task_registry_register(2000, extra) == 0);  // 满
  for (int i = 0; i < 32; ++i) td_task_registry_remove(1000 + i);

  // B. 占位任务 + 以值完成：等待者经 `等待` 取到结果指针。
  void* bt = td_task_new_platform();
  CHECK(td_task_registry_register(3001, bt) == 1);
  void* bw = c9_suspend_ptr_waiter(bt);
  CHECK(g_c9_wait_runs == 1);
  CHECK(td_task_is_done(bw) == 0);
  char* bresult = (char*)td_alloc(TD_PERMISSION_RESULT_SIZE);
  memset(bresult, 0, TD_PERMISSION_RESULT_SIZE);
  bresult[TD_PERMISSION_RESULT_GRANTED_OFF] = 1;
  td_task_complete_with_result(bt, (int64_t)(intptr_t)bresult);
  CHECK(td_task_state(bt) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(3001) == NULL);  // 终态注销
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == bresult);
  CHECK(td_task_state(bw) == TD_TASK_STATE_OK);
  td_task_finish(bw);

  // C. 分发构造的结果对象布局：四组合的 @8/@9 字段（D-69）。
  //    分发在 UI 线程（主线程）上，D-70 条件排空使等待者在分发内
  //    同步恢复——分发返回时等待者已跑完。
  static const int c9_combos[4][2] = {{1, 0}, {0, 0}, {0, 1}, {1, 1}};
  for (int i = 0; i < 4; ++i) {
    void* ct = td_task_new_platform();
    CHECK(td_task_registry_register(3100 + i, ct) == 1);
    void* cw = c9_suspend_ptr_waiter(ct);
    td_task_dispatch_permission_result(3100 + i, c9_combos[i][0],
                                      c9_combos[i][1]);
    CHECK(g_c9_wait_runs == 2);  // 已在分发内排空恢复
    CHECK(td_task_state(cw) == TD_TASK_STATE_OK);
    CHECK(c9_result_byte(g_c9_wait_result,
                         TD_PERMISSION_RESULT_GRANTED_OFF) ==
          c9_combos[i][0]);
    CHECK(c9_result_byte(g_c9_wait_result,
                         TD_PERMISSION_RESULT_PERMANENT_OFF) ==
          c9_combos[i][1]);
    CHECK(td_task_registry_lookup(3100 + i) == NULL);
    td_task_finish(cw);
  }

  // D. 回调线程 ≠ 执行线程：等待者 UI 归属（主线程创建），另一线程
  //    调分发器；恢复只入队不内联执行，主线程排空后等待者在主线程
  //    上跑（D-70 方案 (ii)，R-C7）。
  void* dt = td_task_new_platform();
  CHECK(td_task_registry_register(9001, dt) == 1);
  void* dw = c9_suspend_ptr_waiter(dt);
  CHECK(td_task_ui_queue_depth() == 0);
  g_c9_dispatch_done = 0;
  g_c9_dispatch_on_ui = -1;
  pthread_t dispatcher;
  CHECK(pthread_create(&dispatcher, NULL, c9_helper_dispatch, NULL) == 0);
  c6_wait_flag(&g_c9_dispatch_done, 5000);
  CHECK(g_c9_dispatch_done == 1);
  pthread_join(dispatcher, NULL);
  CHECK(g_c9_dispatch_on_ui == 0);  // 分发线程不是 UI 线程，不排空
  CHECK(td_task_state(dt) == TD_TASK_STATE_OK);
  CHECK(g_c9_wait_runs == 1);  // 恢复只入队、未内联执行
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();  // 主线程（= UI 线程）排空
  CHECK(g_c9_wait_runs == 2);
  CHECK(pthread_equal(g_c9_wait_thread, pthread_self()));
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_GRANTED_OFF) == 1);
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_PERMANENT_OFF) == 0);
  CHECK(td_task_state(dw) == TD_TASK_STATE_OK);
  td_task_finish(dw);

  // E. 未知请求码分发：丢弃并打日志，不崩溃、不入队。
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_dispatch_permission_result(4242, 1, 0);
  CHECK(td_task_ui_queue_depth() == 0);

  // F. 取消后分发丢弃：取消注销登记；取消被等任务会投递一次恢复
  //    （与直接取消等待者不同，见 C6 场景 F 的注释），排空后等待者
  //    以已取消完成；随后到达的回调查不到任务，不崩溃、不再唤醒。
  void* ft = td_task_new_platform();
  CHECK(td_task_registry_register(3201, ft) == 1);
  void* fw = c9_suspend_ptr_waiter(ft);
  CHECK(td_task_cancel(ft) == 1);
  CHECK(td_task_registry_lookup(3201) == NULL);
  CHECK(td_task_ui_queue_depth() == 1);  // 等待者的恢复已入队
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(fw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(fw) == TD_TASK_CANCELLED);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_dispatch_permission_result(3201, 1, 0);  // 陈旧回调，丢弃
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(fw);

  // G. td_request_permission_task 的 fake-JNI 路径（与
  //    test_permission_builtins 同款 fake 夹具）：已授予 → 任务立即
  //    以 {真, 假} 完成，事件同步触发；未授予 → 任务挂起 + 请求发出
  //    + 登记表有条目，随后 td_on_permission_result 回调以值完成；
  //    请求表满 → 任务立即以通用码 1 失败。
  //    fake 活动（td_activity_jobject 经 td_input_init 的 fallback
  //    见 FAKE_ACTIVITY_OBJ，供永久拒绝的 rationale 判定用）。
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  td_event_register(h1, &cls, 5, (void*)handler_record);
  // test_request_table 的满表子测留了 16 条待决请求（码 200..215，
  // 从不摘除）；任务形态的申请须先占表位，故先腾空，G 末尾再原样
  // 补回（不改套件既有的全局状态）。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    td_request_remove(TD_REQUEST_PERMISSION, 200 + i);

  // G1. 已授予：无请求发出、无登记残留，事件同步触发一次。
  g_call_int_ret = 0;  // PERMISSION_GRANTED
  g_call_void_count = 0;
  g_h_calls = 0;
  void* g1 = td_request_permission_task(h1, &perm, 5, 7001);
  CHECK(g1 != NULL);
  CHECK(td_task_state(g1) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(7001) == NULL);
  CHECK(g_call_void_count == 0);
  CHECK(g_h_calls == 1);  // 事件同步触发
  CHECK(g_h_args[1] == 1 && g_h_args[2] == 0);
  void* g1w = c9_suspend_ptr_waiter(g1);  // 已终态：直接取到值
  CHECK(g_c9_wait_runs == 1);
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_GRANTED_OFF) == 1);
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_PERMANENT_OFF) == 0);
  td_task_finish(g1w);

  // G2. 未授予 → 挂起；回调拒绝 + 永久拒绝 → 任务以 (0, 1) 完成，
  //     事件与任务同一回调到达（事件先行）。
  g_call_int_ret = -1;  // PERMISSION_DENIED
  g_call_void_count = 0;
  g_new_object_array_count = 0;
  g_h_calls = 0;
  void* g2 = td_request_permission_task(h1, &perm, 5, 7002);
  CHECK(g2 != NULL);
  CHECK(td_task_is_done(g2) == 0);
  CHECK(td_task_registry_lookup(7002) == g2);
  CHECK(g_call_void_count == 1);  // requestPermissions 已发出
  CHECK(g_call_void_arg1 == 7002);
  void* g2w = c9_suspend_ptr_waiter(g2);
  g_grant_elems[0] = -1;  // PERMISSION_DENIED
  g_call_boolean_ret = 0;  // shouldShow... == false → 永久拒绝
  g_h_calls = 0;
  td_on_permission_result(env, NULL, 0, 7002, FAKE_CLASS_OBJ,
                          FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[1] == 0 && g_h_args[2] == 1);  // 事件侧 (拒绝, 永久)
  CHECK(td_task_state(g2) == TD_TASK_STATE_OK);  // 拒绝不算任务失败
  CHECK(td_task_registry_lookup(7002) == NULL);
  CHECK(g_c9_wait_runs == 2);  // 回调在 UI 线程，分发内已排空
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_GRANTED_OFF) == 0);
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_PERMANENT_OFF) == 1);
  td_task_finish(g2w);

  // G3. 未授予 → 挂起；回调授予 → 任务以 (1, 0) 完成。
  g_call_int_ret = -1;
  g_call_void_count = 0;
  void* g3 = td_request_permission_task(h1, &perm, 5, 7003);
  CHECK(g3 != NULL);
  CHECK(td_task_is_done(g3) == 0);
  void* g3w = c9_suspend_ptr_waiter(g3);
  g_grant_elems[0] = 0;  // PERMISSION_GRANTED
  g_h_calls = 0;
  td_on_permission_result(env, NULL, 0, 7003, FAKE_CLASS_OBJ,
                          FAKE_CLASS_OBJ);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[1] == 1 && g_h_args[2] == 0);
  CHECK(td_task_state(g3) == TD_TASK_STATE_OK);
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_GRANTED_OFF) == 1);
  CHECK(c9_result_byte(g_c9_wait_result,
                       TD_PERMISSION_RESULT_PERMANENT_OFF) == 0);
  td_task_finish(g3w);

  // G4. 请求表满 → 申请发不出去，任务立即以通用码 1 失败，不挂起。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 8000 + i, h1, 5) == 1);
  g_call_void_count = 0;
  void* g4 = td_request_permission_task(h1, &perm, 5, 7004);
  CHECK(g4 != NULL);
  CHECK(td_task_state(g4) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(g4) == 1);
  CHECK(td_task_registry_lookup(7004) == NULL);
  CHECK(g_call_void_count == 0);
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    td_request_remove(TD_REQUEST_PERMISSION, 8000 + i);

  // G5. NULL 入参：不建任务。
  CHECK(td_request_permission_task(NULL, &perm, 5, 7005) == NULL);
  CHECK(td_request_permission_task(h1, NULL, 5, 7005) == NULL);
  // 补回 test_request_table 的满表残留（见 G 开头），恢复进入本
  // 测试前的全局状态。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 200 + i, h1, 1) == 1);

  td_test_reset_tasks();
}

// 第 4 阶段 C10：平台任务形态——TTS（设计稿 §8.3、§9.2；契约见
// DEVIATIONS.md D-72）。场景只用 UI 归属任务（主线程创建、显式排空
// 恢复队列），不依赖工作池；回调线程 ≠ 执行线程场景用裸 pthread
// 调分发器（同 C9 场景 D）。等待者夹具复用 C9 的
// c9_suspend_ptr_waiter（任务<空> 的等待者：结果位无意义，只看
// 终态与恢复次数）。
static int g_c10_dispatch_done;
static int32_t g_c10_dispatch_on_ui;

static void* c10_helper_dispatch_done(void* arg) {
  (void)arg;
  g_c10_dispatch_on_ui = td_task_on_ui_thread();
  td_task_dispatch_tts_done(4006);
  g_c10_dispatch_done = 1;
  return NULL;
}

// 从 NewStringUTF 的最后一次实参里取朗读序号（td_tts_speak_task
// 先建文本串、后建话语编号串，故最后一次即 "td-tts-<序号>"）。
static int64_t c10_seq_from_last_new_string(void) {
  int64_t seq = 0;
  if (sscanf(g_new_string_utf_arg, "td-tts-%lld", (long long*)&seq) != 1)
    return 0;
  return seq;
}

static void test_coro_tts_task_c10(void) {
  td_test_reset_tasks();
  td_test_reset_tts();
  setup_fake_jni();
  void* env = g_fake_jni_env_obj;
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h_tts_obj;
  void* h_tts = &h_tts_obj;
  TdString text = make_td_string("你好");
  TdString cls = make_class_name("示例.演示");

  // A. 分发器：done 以空完成、error 以通用码 1 失败、未知序号丢弃、
  //    序号 0 不分发、取消后分发丢弃。
  // A1. done：等待者在分发内同步恢复（主线程 = UI 线程，D-70 排空）。
  void* at = td_task_new_platform();
  CHECK(td_task_registry_register(4001, at) == 1);
  void* aw = c9_suspend_ptr_waiter(at);
  CHECK(g_c9_wait_runs == 1);
  CHECK(td_task_is_done(aw) == 0);
  td_task_dispatch_tts_done(4001);
  CHECK(g_c9_wait_runs == 2);  // 已在分发内排空恢复
  CHECK(td_task_state(at) == TD_TASK_STATE_OK);
  CHECK(td_task_state(aw) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(4001) == NULL);  // 终态注销
  td_task_finish(aw);
  // A2. error：等待者经 `等待` 传播同一失败（码 1，见 S4-C2 (b1)）。
  void* bt = td_task_new_platform();
  CHECK(td_task_registry_register(4002, bt) == 1);
  void* bw = c9_suspend_ptr_waiter(bt);
  td_task_dispatch_tts_error(4002);
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(bt) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(bt) == 1);
  CHECK(td_task_state(bw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(bw) == 1);
  CHECK(td_task_registry_lookup(4002) == NULL);
  td_task_finish(bw);
  // A3. 未知序号：丢弃并打日志，不崩溃、不入队。
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_dispatch_tts_done(4242);
  td_task_dispatch_tts_error(4243);
  CHECK(td_task_ui_queue_depth() == 0);
  // A4. 序号 0（非任务话语编号）：不分发、不打“查不到”日志——
  //    直接调分发器亦无操作（td_on_tts_* 的解析回 0 时同款跳过）。
  td_task_dispatch_tts_done(0);
  td_task_dispatch_tts_error(0);
  CHECK(td_task_ui_queue_depth() == 0);
  // A5. 取消后分发丢弃：取消注销登记；随后到达的回调查不到任务，
  //    不崩溃、不再唤醒。
  void* ft = td_task_new_platform();
  CHECK(td_task_registry_register(4005, ft) == 1);
  void* fw = c9_suspend_ptr_waiter(ft);
  CHECK(td_task_cancel(ft) == 1);
  CHECK(td_task_registry_lookup(4005) == NULL);
  CHECK(td_task_ui_queue_depth() == 1);  // 等待者的恢复已入队
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(fw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_dispatch_tts_done(4005);  // 陈旧回调，丢弃
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(fw);

  // B. 回调线程 ≠ 执行线程：等待者 UI 归属（主线程创建），另一线程
  //    调分发器；恢复只入队不内联执行，主线程排空后等待者在主线程
  //    上跑（D-70 方案 (ii)，R-C7；同 C9 场景 D）。
  void* dt = td_task_new_platform();
  CHECK(td_task_registry_register(4006, dt) == 1);
  void* dw = c9_suspend_ptr_waiter(dt);
  CHECK(td_task_ui_queue_depth() == 0);
  g_c10_dispatch_done = 0;
  g_c10_dispatch_on_ui = -1;
  pthread_t dispatcher;
  CHECK(pthread_create(&dispatcher, NULL, c10_helper_dispatch_done,
                       NULL) == 0);
  c6_wait_flag(&g_c10_dispatch_done, 5000);
  CHECK(g_c10_dispatch_done == 1);
  pthread_join(dispatcher, NULL);
  CHECK(g_c10_dispatch_on_ui == 0);  // 分发线程不是 UI 线程，不排空
  CHECK(td_task_state(dt) == TD_TASK_STATE_OK);
  CHECK(g_c9_wait_runs == 1);  // 恢复只入队、未内联执行
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();  // 主线程（= UI 线程）排空
  CHECK(g_c9_wait_runs == 2);
  CHECK(pthread_equal(g_c9_wait_thread, pthread_self()));
  CHECK(td_task_state(dw) == TD_TASK_STATE_OK);
  td_task_finish(dw);

  // C. td_on_tts_* 的事件 + 任务共存（fake 话语编号 jstring 路径）：
  //    事件先行（handler 被调），再按编号分发任务；非任务编号只走
  //    事件。句柄 0 回退到活动句柄（见 td_forwarder_handle）。
  td_set_activity_handle(h1);
  td_event_register(h1, &cls, 14, (void*)handler_record);
  td_event_register(h1, &cls, 16, (void*)handler_record);
  td_event_register(h1, &cls, 17, (void*)handler_record);
  // C1. 就绪事件：状态 0 → 事件触发一次，就绪状态置位。
  g_h_calls = 0;
  td_on_tts_init(env, NULL, 0, 0);
  CHECK(g_h_calls == 1);
  CHECK(g_h_args[0] == 0);  // 事件参数：状态 0
  // C2. done：事件一次 + 任务以空完成 + 等待者恢复。
  void* ct = td_task_new_platform();
  CHECK(td_task_registry_register(5001, ct) == 1);
  void* cw = c9_suspend_ptr_waiter(ct);
  g_fake_tts_id_override = "td-tts-5001";
  g_h_calls = 0;
  td_on_tts_done(env, NULL, 0, FAKE_TTS_ID_JSTR);
  CHECK(g_h_calls == 1);  // 事件侧
  CHECK(g_h_args[0] != 0);  // 事件参数：话语编号文本指针
  CHECK(td_task_state(ct) == TD_TASK_STATE_OK);
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(cw) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(5001) == NULL);
  td_task_finish(cw);
  // C3. error：事件一次 + 任务以通用码 1 失败 + 等待者传播失败。
  void* et = td_task_new_platform();
  CHECK(td_task_registry_register(5002, et) == 1);
  void* ew = c9_suspend_ptr_waiter(et);
  g_fake_tts_id_override = "td-tts-5002";
  g_h_calls = 0;
  td_on_tts_error(env, NULL, 0, FAKE_TTS_ID_JSTR);
  CHECK(g_h_calls == 1);
  CHECK(td_task_state(et) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(et) == 1);
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(ew) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(ew) == 1);
  td_task_finish(ew);
  // C4. 非任务编号（事件形态 "u1"）：事件一次，无分发、不入队。
  CHECK(td_task_ui_queue_depth() == 0);
  g_fake_tts_id_override = "u1";
  g_h_calls = 0;
  td_on_tts_done(env, NULL, 0, FAKE_TTS_ID_JSTR);
  CHECK(g_h_calls == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  // C5. NULL 编号：事件一次，无分发。
  g_h_calls = 0;
  td_on_tts_done(env, NULL, 0, NULL);
  CHECK(g_h_calls == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  g_fake_tts_id_override = NULL;

  // D. td_tts_speak_task 的 fake-JNI 路径（fake 活动 + VM，供
  //    td_jni_env；与 test_permission_builtins 同款夹具）。
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  // D1. 未就绪（onInit -1）：任务立即以就绪失败码 -1 失败，不调
  //    speak，不挂起。注意码 -1 与取消码数值相同，以状态区分。
  g_h_calls = 0;
  td_on_tts_init(env, NULL, 0, -1);
  CHECK(g_h_calls == 1);
  g_call_int_count = 0;
  void* d1 = td_tts_speak_task(h_tts, &text);
  CHECK(d1 != NULL);
  CHECK(td_task_state(d1) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d1) == -1);
  CHECK(g_call_int_count == 0);  // speak 未调
  // D2. onInit 从未到达：任务立即以通用码 1 失败。
  td_test_reset_tts();
  void* d2 = td_tts_speak_task(h_tts, &text);
  CHECK(d2 != NULL);
  CHECK(td_task_state(d2) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d2) == 1);
  CHECK(g_call_int_count == 0);
  // D3. 就绪 + speak 成功（返回 0）：任务挂起，speak 已调一次，
  //    话语编号为 "td-tts-<序号>"，登记表有条目；随后 done 回调以
  //    空完成任务，等待者恢复，事件也触发一次。
  td_on_tts_init(env, NULL, 0, 0);
  g_call_int_ret = 0;  // TextToSpeech.SUCCESS
  g_call_int_count = 0;
  g_new_string_utf_count = 0;
  void* d3 = td_tts_speak_task(h_tts, &text);
  CHECK(d3 != NULL);
  CHECK(td_task_is_done(d3) == 0);
  CHECK(g_call_int_count == 1);  // speak 已调
  CHECK(g_call_int_obj == h_tts);  // 接收者即传入的 TTS 对象
  int64_t d3_seq = c10_seq_from_last_new_string();
  CHECK(d3_seq > 0);
  CHECK(td_task_registry_lookup(d3_seq) == d3);
  void* d3w = c9_suspend_ptr_waiter(d3);
  char d3_id[32];
  snprintf(d3_id, sizeof(d3_id), "td-tts-%lld", (long long)d3_seq);
  g_fake_tts_id_override = d3_id;
  g_h_calls = 0;
  td_on_tts_done(env, NULL, 0, FAKE_TTS_ID_JSTR);
  CHECK(g_h_calls == 1);  // done 事件
  CHECK(td_task_state(d3) == TD_TASK_STATE_OK);
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(d3w) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(d3_seq) == NULL);
  td_task_finish(d3w);
  g_fake_tts_id_override = NULL;
  // D4. 就绪 + speak 返回 ERROR（-1）：任务立即以 speak 返回值
  //    失败，登记注销。
  g_call_int_ret = -1;  // TextToSpeech.ERROR
  g_call_int_count = 0;
  void* d4 = td_tts_speak_task(h_tts, &text);
  CHECK(d4 != NULL);
  CHECK(td_task_state(d4) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d4) == -1);
  CHECK(g_call_int_count == 1);  // speak 已调
  CHECK(td_task_registry_lookup(c10_seq_from_last_new_string()) == NULL);
  // D5. 就绪 + speak 抛 JNI 异常：任务立即以通用码 1 失败。
  g_call_int_ret = 0;
  g_raise_exception_in_call_int = 1;
  void* d5 = td_tts_speak_task(h_tts, &text);
  g_raise_exception_in_call_int = 0;
  CHECK(d5 != NULL);
  CHECK(td_task_state(d5) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d5) == 1);
  // D6. NULL 入参：不建任务。
  CHECK(td_tts_speak_task(NULL, &text) == NULL);
  CHECK(td_tts_speak_task(h_tts, NULL) == NULL);
  // D7. 就绪状态翻转：init(-1) → 未就绪，init(0) → 就绪。
  td_on_tts_init(env, NULL, 0, -1);
  void* d7a = td_tts_speak_task(h_tts, &text);
  CHECK(td_task_state(d7a) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d7a) == -1);
  td_on_tts_init(env, NULL, 0, 0);
  g_call_int_ret = 0;
  void* d7b = td_tts_speak_task(h_tts, &text);
  CHECK(td_task_is_done(d7b) == 0);
  CHECK(td_task_registry_lookup(c10_seq_from_last_new_string()) == d7b);
  // 清掉 D7 挂起的任务（取消即终态注销，不留登记残留给后续测试）。
  CHECK(td_task_cancel(d7b) == 1);
  CHECK(td_task_registry_lookup(c10_seq_from_last_new_string()) == NULL);

  td_set_activity_handle(NULL);
  td_test_reset_tts();
  td_test_reset_tasks();
}

// 第 4 阶段 B1-1：通知任务形态（设计稿 §3；D-81）。fake-JNI 路径
// （fake 活动 + VM，与 C10 D 节同款夹具）：成功完成、未授权 -1、
// 频道失败 -2、SDK 判定（32 跳过检查、33 查）、notify 抛异常 →
// 通用码 1、助手缺失负面对照（静态字段槽缺失 / notify 方法缺失）、
// NULL 入参、无 JNIEnv、无活动。`等待` 传播只验同步终态任务上的
// waiter（已完成/已失败任务的 waiter 立即取终态，与 C9 G1 同款）。
static void test_coro_notify_task_b1_1(void) {
  td_test_reset_tasks();
  setup_fake_jni();
  td_test_reset_jni();
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString title = make_td_string("标题");
  TdString body = make_td_string("正文");

  // fake 活动 + VM：td_input_init 装活动并填 JNI 缓存
  // （checkSelfPermission 槽 1 须已填，否则权限检查走“无绑定”分支）。
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_CHECK_PERMISSION) != NULL);

  // A. 成功（SDK 34，已授予）：任务以空完成；渠道以重要度 3 创建、
  // Builder 以活动对象构造、小图标为框架 drawable id、notify(1, …)
  // 恰调一次；不进登记表（同步完成、无后续回调——无句柄可查，改由
  // waiter 立即取终态验证：已完成任务的 waiter 只跑一次即 OK）。
  g_fake_sdk_int = 34;
  g_call_int_ret = 0;  // PERMISSION_GRANTED
  g_notify_called = 0;
  g_create_channel_count = 0;
  g_channel_ctor_called = 0;
  g_builder_ctor_called = 0;
  g_set_icon_id = -1;
  void* a = td_notify_post_task(h1, &title, &body);
  CHECK(a != NULL);
  CHECK(td_task_state(a) == TD_TASK_STATE_OK);
  CHECK(g_create_channel_count == 1);
  CHECK(g_create_channel_obj == FAKE_NEW_OBJ);
  CHECK(g_channel_ctor_called == 1);
  CHECK(g_channel_ctor_arg2 == 3);  // IMPORTANCE_DEFAULT
  CHECK(g_builder_ctor_called == 1);
  CHECK(g_builder_ctor_arg0 == FAKE_ACTIVITY_OBJ);
  CHECK(g_set_title_mid != NULL && g_set_text_mid != NULL);
  CHECK(g_build_mid != NULL && g_notify_mid != NULL);
  CHECK(g_set_icon_id == g_fake_icon_id);
  CHECK(g_notify_called == 1);
  CHECK(g_notify_id == 1);  // 固定通知 id 1
  void* aw = c9_suspend_ptr_waiter(a);
  CHECK(g_c9_wait_runs == 1);
  CHECK(td_task_state(aw) == TD_TASK_STATE_OK);
  td_task_finish(aw);

  // B. 未授权（SDK 34，DENIED）：任务立即以 -1 失败，频道未建、
  // 未调 notify；等待者传播 -1 失败（状态 FAILED、码 -1——不是取消，
  // 取消态的码也是 -1，以状态区分，见 D-72 同款规则）。
  g_fake_sdk_int = 34;
  g_call_int_ret = -1;  // PERMISSION_DENIED
  int nobj_before = g_new_object_count;
  g_notify_called = 0;
  g_create_channel_count = 0;
  void* b = td_notify_post_task(h1, &title, &body);
  CHECK(b != NULL);
  CHECK(td_task_state(b) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(b) == -1);
  CHECK(g_notify_called == 0);
  CHECK(g_create_channel_count == 0);
  CHECK(g_new_object_count == nobj_before);  // 未建任何 Java 对象
  void* bw = c9_suspend_ptr_waiter(b);
  CHECK(g_c9_wait_runs == 1);
  CHECK(td_task_state(bw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(bw) == -1);
  td_task_finish(bw);

  // C. SDK 判定：API 32 跳过权限检查——checkSelfPermission 未调
  // （调用计数不变），即使 fake 的检查会返 DENIED 也照常发送成功。
  g_fake_sdk_int = 32;
  g_call_int_ret = -1;  // 若查了就会拒
  int ci_before = g_call_int_count;
  g_notify_called = 0;
  void* c = td_notify_post_task(h1, &title, &body);
  CHECK(c != NULL);
  CHECK(td_task_state(c) == TD_TASK_STATE_OK);
  CHECK(g_call_int_count == ci_before);
  CHECK(g_notify_called == 1);
  CHECK(g_notify_id == 1);

  // C2. SDK 判定边界：API 33 查权限——检查恰调一次，未授予即 -1。
  g_fake_sdk_int = 33;
  g_call_int_ret = -1;
  ci_before = g_call_int_count;
  g_notify_called = 0;
  void* c2 = td_notify_post_task(h1, &title, &body);
  CHECK(c2 != NULL);
  CHECK(td_task_state(c2) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(c2) == -1);
  CHECK(g_call_int_count == ci_before + 1);
  CHECK(g_notify_called == 0);

  // D. 频道失败（createNotificationChannel 抛异常）：任务以 -2
  // 失败，notify 未调。
  g_fake_sdk_int = 34;
  g_call_int_ret = 0;
  g_create_channel_fail = 1;
  g_notify_called = 0;
  void* d = td_notify_post_task(h1, &title, &body);
  g_create_channel_fail = 0;
  CHECK(d != NULL);
  CHECK(td_task_state(d) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d) == -2);
  CHECK(g_notify_called == 0);

  // E. notify 抛异常：任务以通用码 1 失败（设计稿 §3.2：其余失败
  // 一律归通用码 1，不得静默挂起）。
  g_fake_sdk_int = 34;
  g_call_int_ret = 0;
  g_notify_throws = 1;
  g_notify_called = 0;
  void* e = td_notify_post_task(h1, &title, &body);
  g_notify_throws = 0;
  CHECK(e != NULL);
  CHECK(td_task_state(e) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(e) == 1);
  CHECK(g_notify_called == 1);  // 已调出、抛错在调用内

  // F. 负面对照 1：静态字段读助手缺失（GetStaticFieldID 槽为空，
  // 模拟旧形态/缺失助手）——SDK 读不到按 >= 33 处理、图标解析失败，
  // 任务以通用码 1 失败，notify 未调（不是静默成功、不是崩溃）。
  // 槽位事后恢复，供后续场景用。
  void* saved144 = g_env_table[144];
  g_env_table[144] = NULL;
  g_fake_sdk_int = 34;
  g_call_int_ret = 0;
  g_notify_called = 0;
  void* f = td_notify_post_task(h1, &title, &body);
  g_env_table[144] = saved144;
  CHECK(f != NULL);
  CHECK(td_task_state(f) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(f) == 1);
  CHECK(g_notify_called == 0);

  // F2. 负面对照 2：notify 方法缺失（GetMethodID 探针拒识，模拟
  // 无 notify 的旧载体）——任务以通用码 1 失败，notify 未调。
  g_get_method_id_null_names[0] = "notify";
  g_get_method_id_null_count = 1;
  g_fake_sdk_int = 34;
  g_call_int_ret = 0;
  g_notify_called = 0;
  void* f2 = td_notify_post_task(h1, &title, &body);
  g_get_method_id_null_count = 0;
  CHECK(f2 != NULL);
  CHECK(td_task_state(f2) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(f2) == 1);
  CHECK(g_notify_called == 0);

  // G. NULL 入参：不建任务。
  CHECK(td_notify_post_task(NULL, &title, &body) == NULL);
  CHECK(td_notify_post_task(h1, NULL, &body) == NULL);
  CHECK(td_notify_post_task(h1, &title, NULL) == NULL);

  // H. 无 JNIEnv：任务以通用码 1 失败；随后重装 fake 活动恢复。
  td_test_reset_jni();
  void* n = td_notify_post_task(h1, &title, &body);
  CHECK(n != NULL);
  CHECK(td_task_state(n) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(n) == 1);
  td_input_init(&g_fake_activity);

  // I. 无活动：任务以通用码 1 失败；随后重装活动恢复（后续测试各
  // 自装夹具，此处只求本测试不留脏状态）。
  td_test_reset_activity();
  void* i = td_notify_post_task(h1, &title, &body);
  CHECK(i != NULL);
  CHECK(td_task_state(i) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(i) == 1);
  td_input_init(&g_fake_activity);

  td_test_reset_tasks();
}

// D-INT-104：挂起任务登记表句柄命名空间与 TTS 话语被停止
// （V-C2 第 2、3 轮回归：`task registry: duplicate handle 2,
// rejected`）。两处根因见 DEVIATIONS.md D-77：(a) 权限请求码与
// TTS 朗读序号共用裸 int64 句柄空间（序号 2 撞请求码 2）；(b)
// 被 QUEUE_FLUSH 冲掉的话语只发 onStop、不发 onDone，无 onStop
// 分发时任务永挂起、登记条目永泄漏。
static void test_coro_task_registry_dint104(void) {
  td_test_reset_tasks();
  td_test_reset_tts();
  setup_fake_jni();
  void* env = g_fake_jni_env_obj;
  static char h_tts_obj;
  void* h_tts = &h_tts_obj;
  TdString text = make_td_string("你好");

  // A. 同一登记表多轮创建/完成/再创建不撞句柄（权限码 2 三轮）。
  for (int round = 0; round < 3; ++round) {
    void* pt = td_task_new_platform();
    CHECK(td_task_registry_register(2, pt) == 1);
    td_task_complete(pt);
    CHECK(td_task_registry_lookup(2) == NULL);
  }

  // B. 命名空间分段：两次 speak 的任务均挂起中，权限码 2 仍可登记。
  //    负面对照：旧代码下朗读序号从 1 起，第二次 speak 占句柄 2，
  //    此处登记即被拒（CHECK 失败）。
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  td_on_tts_init(env, NULL, 0, 0);  // 就绪（事件 14 无订阅，丢弃）
  g_call_int_ret = 0;                // speak 返回 SUCCESS
  g_call_int_count = 0;
  void* s1 = td_tts_speak_task(h_tts, &text);
  void* s2 = td_tts_speak_task(h_tts, &text);
  CHECK(s1 != NULL && s2 != NULL);
  CHECK(td_task_is_done(s1) == 0 && td_task_is_done(s2) == 0);
  int64_t s2_seq = c10_seq_from_last_new_string();
  CHECK(s2_seq == TD_TASK_HANDLE_TTS_BASE + 2);
  CHECK(td_task_registry_lookup(s2_seq) == s2);
  void* pt = td_task_new_platform();
  CHECK(td_task_registry_register(2, pt) == 1);  // 权限码 2，不撞
  CHECK(td_task_registry_lookup(2) == pt);
  // C. onStop 分发：被冲掉的话语以通用码 1 失败、注销登记；
  //    权限任务不受影响；句柄可重新登记。
  td_task_dispatch_tts_stop(s2_seq);
  CHECK(td_task_state(s2) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(s2) == 1);
  CHECK(td_task_registry_lookup(s2_seq) == NULL);
  CHECK(td_task_registry_lookup(2) == pt);
  td_task_complete(pt);
  CHECK(td_task_registry_lookup(2) == NULL);
  void* pt2 = td_task_new_platform();
  CHECK(td_task_registry_register(2, pt2) == 1);
  td_task_complete(pt2);
  // 第一句话语仍挂起：done 到达即完成、注销（s1 不受 onStop 影响）。
  int64_t s1_seq = s2_seq - 1;
  td_task_dispatch_tts_done(s1_seq);
  CHECK(td_task_state(s1) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(s1_seq) == NULL);

  // D. td_on_tts_stop 的 fake 话语编号路径：第 4 阶段 B1-2 起
  //    onStop 另发 19 号事件——本处未订阅 19 号事件块（g_h_calls
  //    仍为 0，事件被丢弃），任务以通用码 1 失败、等待者传播失败。
  //    事件块跑不跑只看订阅，与任务分发无关（见
  //    test_coro_tts_stop_event_b1_2）。
  void* st = td_task_new_platform();
  CHECK(td_task_registry_register(TD_TASK_HANDLE_TTS_BASE + 5003, st) == 1);
  void* sw = c9_suspend_ptr_waiter(st);
  char stop_id[32];
  snprintf(stop_id, sizeof(stop_id), "td-tts-%lld",
           (long long)(TD_TASK_HANDLE_TTS_BASE + 5003));
  g_fake_tts_id_override = stop_id;
  g_h_calls = 0;
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(g_h_calls == 0);  // 无事件
  CHECK(td_task_state(st) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(st) == 1);
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(sw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(sw) == 1);
  CHECK(td_task_registry_lookup(TD_TASK_HANDLE_TTS_BASE + 5003) == NULL);
  td_task_finish(sw);
  g_fake_tts_id_override = NULL;
  // E. 未知序号 / 序号 0：丢弃，不入队、不崩溃。
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_dispatch_tts_stop(TD_TASK_HANDLE_TTS_BASE + 4242);
  td_task_dispatch_tts_stop(0);
  CHECK(td_task_ui_queue_depth() == 0);

  td_set_activity_handle(NULL);
  td_test_reset_tts();
  td_test_reset_tasks();
}

// 第 4 阶段 B1-2：语音朗读停止事件（事件块，19 号；设计稿 §4；
// S4-B1-N2/N3）。只测运行时挂接点 td_on_tts_stop（fake 话语编号
// jstring 路径）与事件分发：事件块跑、任务分发在先、任务已终态/
// 无任务时事件照发、取消不产生停止事件；负面对照为修前形态
// （只走任务分发）。
static void* g_b12_task;
static int g_b12_task_state_at_fire;
static int g_b12_calls;
static const TdString* g_b12_id_text;

static int64_t b1_2_handler(void* h, int64_t a0, int64_t a1, int64_t a2,
                            int64_t a3, int64_t a4, int64_t a5,
                            int64_t a6) {
  (void)h;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  ++g_b12_calls;
  g_b12_id_text = (const TdString*)(intptr_t)a0;
  // 挂接顺序断言：事件块跑时任务分发已完成——任务须已是终态。
  g_b12_task_state_at_fire =
      g_b12_task != NULL ? td_task_state(g_b12_task) : -1;
  return 0;
}

static void test_coro_tts_stop_event_b1_2(void) {
  td_test_reset_tasks();
  td_test_reset_tts();
  setup_fake_jni();
  void* env = g_fake_jni_env_obj;
  static char h_obj;
  void* h = &h_obj;
  TdString cls = make_class_name("示例.演示");
  td_set_activity_handle(h);
  td_event_register(h, &cls, TD_EVENT_TTS_STOPPED, (void*)b1_2_handler);

  // A. onStop 到达时事件块跑、任务以通用码 1 失败；任务分发在先
  //    （handler 内任务已 FAILED）、事件块在后。
  void* st = td_task_new_platform();
  CHECK(td_task_registry_register(TD_TASK_HANDLE_TTS_BASE + 6001, st) == 1);
  void* sw = c9_suspend_ptr_waiter(st);
  CHECK(g_c9_wait_runs == 1);
  char stop_id[32];
  snprintf(stop_id, sizeof(stop_id), "td-tts-%lld",
           (long long)(TD_TASK_HANDLE_TTS_BASE + 6001));
  g_fake_tts_id_override = stop_id;
  g_b12_calls = 0;
  g_b12_task = st;
  g_b12_task_state_at_fire = -1;
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(g_b12_calls == 1);
  TdString want_id = make_td_string(stop_id);
  CHECK(g_b12_id_text != NULL &&
        td_string_eq(g_b12_id_text, &want_id) == 1);
  CHECK(g_b12_task_state_at_fire == TD_TASK_STATE_FAILED);
  CHECK(td_task_state(st) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(st) == 1);
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(sw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(sw) == 1);
  CHECK(td_task_registry_lookup(TD_TASK_HANDLE_TTS_BASE + 6001) == NULL);
  td_task_finish(sw);
  g_fake_tts_id_override = NULL;

  // B. 任务已终态 / 从未建任务时 onStop 照发事件（事件与任务独立）。
  // B1. 任务已完成（登记已注销）：事件照发。
  void* done_task = td_task_new_platform();
  CHECK(td_task_registry_register(TD_TASK_HANDLE_TTS_BASE + 6002,
                                  done_task) == 1);
  td_task_complete(done_task);
  CHECK(td_task_registry_lookup(TD_TASK_HANDLE_TTS_BASE + 6002) == NULL);
  char done_id[32];
  snprintf(done_id, sizeof(done_id), "td-tts-%lld",
           (long long)(TD_TASK_HANDLE_TTS_BASE + 6002));
  g_fake_tts_id_override = done_id;
  g_b12_task = done_task;
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(g_b12_calls == 2);
  TdString want_done = make_td_string(done_id);
  CHECK(g_b12_id_text != NULL &&
        td_string_eq(g_b12_id_text, &want_done) == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  // B2. 从未建任务（未知序号）：事件照发。
  char unknown_id[32];
  snprintf(unknown_id, sizeof(unknown_id), "td-tts-%lld",
           (long long)(TD_TASK_HANDLE_TTS_BASE + 6003));
  g_fake_tts_id_override = unknown_id;
  g_b12_task = NULL;
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 0);
  CHECK(g_b12_calls == 3);
  TdString want_unknown = make_td_string(unknown_id);
  CHECK(g_b12_id_text != NULL &&
        td_string_eq(g_b12_id_text, &want_unknown) == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  // B3. 非任务编号（事件形态朗读 "u1"）：事件照发，包带原编号。
  g_fake_tts_id_override = "u1";
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(g_b12_calls == 4);
  TdString want_u1 = make_td_string("u1");
  CHECK(g_b12_id_text != NULL &&
        td_string_eq(g_b12_id_text, &want_u1) == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  g_fake_tts_id_override = NULL;

  // C. 取消不产生停止事件：取消只置标志、不调 onStop——取消后
  //    事件块一次也未跑（朗读继续到 onDone 是真机行为，本处只钉
  //    “取消本身不发事件”）。
  void* ct = td_task_new_platform();
  CHECK(td_task_registry_register(TD_TASK_HANDLE_TTS_BASE + 6004, ct) == 1);
  void* cw = c9_suspend_ptr_waiter(ct);
  CHECK(g_c9_wait_runs == 1);
  CHECK(td_task_cancel(ct) == 1);
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(cw) == TD_TASK_STATE_CANCELLED);
  CHECK(g_b12_calls == 4);  // 取消后无停止事件
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(cw);

  // D. 负面对照（修前形态）：只走任务分发时事件不发——旧
  //    td_on_tts_stop 只调 td_task_dispatch_tts_stop、不调
  //    td_event_fire；直接调分发器须只失败任务、不跑事件块。
  void* dt = td_task_new_platform();
  CHECK(td_task_registry_register(TD_TASK_HANDLE_TTS_BASE + 6005, dt) == 1);
  void* dw = c9_suspend_ptr_waiter(dt);
  CHECK(g_c9_wait_runs == 1);
  td_task_dispatch_tts_stop(TD_TASK_HANDLE_TTS_BASE + 6005);
  CHECK(td_task_state(dt) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(dt) == 1);
  CHECK(g_b12_calls == 4);  // 分发器不发事件
  CHECK(g_c9_wait_runs == 2);
  CHECK(td_task_state(dw) == TD_TASK_STATE_FAILED);
  td_task_finish(dw);

  // E. env 为 NULL：无操作，不崩溃、不发事件。
  td_on_tts_stop(NULL, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(g_b12_calls == 4);

  g_fake_tts_id_override = NULL;
  td_set_activity_handle(NULL);
  td_test_reset_tts();
  td_test_reset_tasks();
}

// 第 4 阶段 B1-3：语音朗读停止事件的桥方法
// `下一次语音朗读停止(): 任务<文本>`（设计稿 §4；S4-B1-2 (c)）。
// 只测运行时入口与完成路径：桥等待者在 onStop 时完成、值为话语
// 编号；事件块先跑、桥后完成；负面对照为修前形态（只走任务分发）。
// 本测试复用后方 E4 节的夹具（e4_handler_consume /
// e4_entry_wait_ptr / e4_suspend_ptr_waiter 与 g_e4_* 全局量），
// 故先行前置声明（定义在 test_bridge_event_fire_hookup_e4 之前）。
static int64_t e4_handler_consume(void* h, int64_t a0, int64_t a1,
                                  int64_t a2, int64_t a3, int64_t a4,
                                  int64_t a5, int64_t a6);
static void e4_entry_wait_ptr(void* frame);
static void* e4_suspend_ptr_waiter(void* awaited, void (*entry)(void*));
static int g_e4_tick;
static int g_e4_handler_tick;
static int g_e4_waiter_tick;
static int g_e4_wait_runs;
static void* g_e4_wait_result;
static void test_coro_tts_stop_bridge_b1_3(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_tts();
  setup_fake_jni();
  void* env = g_fake_jni_env_obj;
  static char h_obj;
  void* h = &h_obj;
  static char h_other_obj;
  void* h_other = &h_other_obj;
  TdString cls = make_class_name("示例.演示");
  td_set_activity_handle(h);
  td_event_register(h, &cls, TD_EVENT_TTS_STOPPED,
                    (void*)e4_handler_consume);

  // A. 桥等待者在 onStop 时完成、值为话语编号；事件块先跑、桥后完成。
  g_e4_tick = 0;
  g_e4_handler_tick = 0;
  void* bt = td_bridge_next_tts_stop(h, 0);
  CHECK(bt != NULL);
  CHECK(td_task_state(bt) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h, TD_EVENT_TTS_STOPPED, NULL) == bt);
  void* bw = e4_suspend_ptr_waiter(bt, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  char stop_id[32];
  snprintf(stop_id, sizeof(stop_id), "td-tts-%lld",
           (long long)(TD_TASK_HANDLE_TTS_BASE + 7001));
  g_fake_tts_id_override = stop_id;
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(g_e4_handler_tick == 1);  // 事件块先跑
  CHECK(g_e4_waiter_tick == 2);   // 桥恢复段后跑
  CHECK(td_task_state(bt) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  TdString want_id = make_td_string(stop_id);
  CHECK(g_e4_wait_result != NULL &&
        td_string_eq((const TdString*)g_e4_wait_result, &want_id) == 1);
  CHECK(td_task_state(bw) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h, TD_EVENT_TTS_STOPPED, NULL) == NULL);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(bw);
  g_fake_tts_id_override = NULL;

  // B. 负面对照（修前形态）：只走任务分发时桥等待者不完成——旧
  //    td_on_tts_stop 只调 td_task_dispatch_tts_stop、不发事件，
  //    桥完成点在 td_event_fire 内，永不到达。
  void* bt2 = td_bridge_next_tts_stop(h, 0);
  CHECK(bt2 != NULL);
  void* bw2 = e4_suspend_ptr_waiter(bt2, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  td_task_dispatch_tts_stop(TD_TASK_HANDLE_TTS_BASE + 7001);
  CHECK(td_task_state(bt2) == TD_TASK_STATE_PENDING);
  CHECK(g_e4_wait_runs == 1);  // 等待者未恢复
  CHECK(td_bridge_lookup(h, TD_EVENT_TTS_STOPPED, NULL) == bt2);
  CHECK(td_task_cancel(bt2) == 1);  // 清理：取消即终态摘除
  td_task_drain_ui_resumes();
  CHECK(g_e4_wait_runs == 2);
  CHECK(td_task_state(bw2) == TD_TASK_STATE_CANCELLED);
  CHECK(td_bridge_lookup(h, TD_EVENT_TTS_STOPPED, NULL) == NULL);
  td_task_finish(bw2);

  // C. 句柄隔离：另一句柄的 onStop 不完成本句柄的桥等待者；回退
  //    到活动句柄（handle 0）的 onStop 才完成。
  void* bt3 = td_bridge_next_tts_stop(h, 0);
  void* bw3 = e4_suspend_ptr_waiter(bt3, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  g_fake_tts_id_override = stop_id;
  td_on_tts_stop(env, NULL, (int64_t)(intptr_t)h_other, FAKE_TTS_ID_JSTR,
                 1);
  CHECK(td_task_state(bt3) == TD_TASK_STATE_PENDING);
  CHECK(g_e4_wait_runs == 1);
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);  // 回退到 h
  CHECK(td_task_state(bt3) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result != NULL &&
        td_string_eq((const TdString*)g_e4_wait_result, &want_id) == 1);
  td_task_finish(bw3);
  g_fake_tts_id_override = NULL;

  // D. 已取消的桥等待者不被 onStop 完成（E6 终态摘除是主路径）。
  void* bt4 = td_bridge_next_tts_stop(h, 0);
  void* bw4 = e4_suspend_ptr_waiter(bt4, e4_entry_wait_ptr);
  CHECK(td_task_cancel(bt4) == 1);
  td_task_drain_ui_resumes();
  CHECK(td_task_state(bw4) == TD_TASK_STATE_CANCELLED);
  CHECK(td_bridge_lookup(h, TD_EVENT_TTS_STOPPED, NULL) == NULL);
  g_fake_tts_id_override = stop_id;
  td_on_tts_stop(env, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(td_task_state(bt4) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(bw4);
  g_fake_tts_id_override = NULL;

  // E. env 为 NULL：无操作，不崩溃，桥等待者仍挂起；NULL 句柄不建任务。
  void* bt5 = td_bridge_next_tts_stop(h, 0);
  void* bw5 = e4_suspend_ptr_waiter(bt5, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  td_on_tts_stop(NULL, NULL, 0, FAKE_TTS_ID_JSTR, 1);
  CHECK(td_task_state(bt5) == TD_TASK_STATE_PENDING);
  CHECK(g_e4_wait_runs == 1);
  CHECK(td_bridge_next_tts_stop(NULL, 0) == NULL);
  CHECK(td_task_cancel(bt5) == 1);  // 清理
  td_task_drain_ui_resumes();
  CHECK(td_task_state(bw5) == TD_TASK_STATE_CANCELLED);
  td_task_finish(bw5);

  g_fake_tts_id_override = NULL;
  td_set_activity_handle(NULL);
  td_test_reset_bridge();
  td_test_reset_tts();
  td_test_reset_tasks();
}

// 第 4 阶段 C13：任务事件通用转发 td_on_task_event（设计稿 §9.1；
// D-73）。只测运行时 handler 本体（载体 Dalvik 体由 dex 套件逐码元
// 断言；注册由 test_register_carrier_natives 断言）。
static int g_c13_runs = 0;
static void c13_entry_run_once(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  ++g_c13_runs;
  td_task_complete(self);
}

static void test_coro_task_event_c13(void) {
  td_test_reset_tasks();
  void* env = g_fake_jni_env_obj;

  // A. env 为 NULL：无操作，不崩溃。
  td_on_task_event(NULL, NULL, 0, 2, 7101);

  // B. 未知 event_no：只打日志，不查表、不恢复。
  void* bt = td_task_new_platform();
  CHECK(td_task_registry_register(7101, bt) == 1);
  CHECK(td_task_ui_queue_depth() == 0);
  td_on_task_event(env, NULL, 0, 99, 7101);
  CHECK(td_task_state(bt) == TD_TASK_STATE_PENDING);
  CHECK(td_task_ui_queue_depth() == 0);

  // C. arg == 0（TTS 侧）：无句柄可查，不恢复。
  td_on_task_event(env, NULL, 0, 16, 0);
  CHECK(td_task_state(bt) == TD_TASK_STATE_PENDING);
  CHECK(td_task_ui_queue_depth() == 0);

  // D. 数字句柄查到 pending 任务：恢复投递（UI 归属入队），排空后
  //    入口执行。注意：本方法不完成任务——只恢复；任务本身仍
  //    pending 直到入口跑完（入口内 td_task_complete）。
  g_c13_runs = 0;
  void* frame = c6_make_frame();
  void* ft = td_task_new(frame, c13_entry_run_once);
  CHECK(td_task_registry_register(7102, ft) == 1);
  CHECK(td_task_is_done(ft) == 0);
  td_on_task_event(env, NULL, 0, 2, 7102);
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(g_c13_runs == 0);  // 只入队，未内联执行
  td_task_drain_ui_resumes();
  CHECK(g_c13_runs == 1);
  CHECK(td_task_state(ft) == TD_TASK_STATE_OK);
  CHECK(td_task_registry_lookup(7102) == NULL);  // 终态注销

  // E. 查不到（已完成并注销 / 从未登记）：静默丢弃，不崩溃、不入队。
  //    这是载体“既有转发先、通用转发后”顺序下的常态：既有分发器
  //    已完成任务，通用转发到达时查不到。
  td_on_task_event(env, NULL, 0, 2, 7102);  // 刚注销
  td_on_task_event(env, NULL, 0, 17, 9999);  // 从未登记
  CHECK(td_task_ui_queue_depth() == 0);

  // F. 终态任务：td_task_resume 是无操作，不入队。bt 仍 pending，
  //    先取消它（取消即终态注销），再调通用转发。
  CHECK(td_task_cancel(bt) == 1);
  CHECK(td_task_registry_lookup(7101) == NULL);
  td_on_task_event(env, NULL, 0, 2, 7101);
  CHECK(td_task_ui_queue_depth() == 0);

  td_test_reset_tasks();
}

// 第 4 阶段 E3：运行时桥等待者表（设计稿 §5.1/§5.2；S4-E3 (a)）。
// 覆盖设计稿 §10 E3 行的四种路径：登记 / 重复登记 / 表满 / 未注册动作。
static void test_bridge_waiter_table_e3(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  static char h1_obj;
  void* h1 = &h1_obj;

  // A. 登记成功：桥入口返回任务、表里查到条目；任务挂起（完成是 E4 的事）。
  void* t1 = td_bridge_next_key_down(h1, 0);
  CHECK(t1 != NULL);
  CHECK(td_task_state(t1) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == t1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_UP, NULL) == NULL);
  static char h2_obj;
  void* h2 = &h2_obj;
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == NULL);
  // 其余 4 个非广播入口同款：各回任务、各在表里（键含事件号）。
  void* tu = td_bridge_next_key_up(h1, 0);
  void* tdn = td_bridge_next_touch_down(h1, 0);
  void* tup = td_bridge_next_touch_up(h1, 0);
  void* pf = td_bridge_next_page_finished(h1, 0);
  CHECK(tu != NULL && tdn != NULL && tup != NULL && pf != NULL);
  CHECK(td_task_state(tu) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(tdn) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(tup) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(pf) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_UP, NULL) == tu);
  CHECK(td_bridge_lookup(h1, TD_EVENT_TOUCH_DOWN, NULL) == tdn);
  CHECK(td_bridge_lookup(h1, TD_EVENT_TOUCH_UP, NULL) == tup);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_FINISHED, NULL) == pf);
  // 广播入口：动作已注册接收器时登记成功；filter 按内容比对——另
  // 一份相同内容的 TdString 查到同一条目，不同动作查不到。
  TdString ping = make_td_string("com.example.bridge.PING");
  CHECK(td_receiver_register(h1, TD_EVENT_BROADCAST,
                             "com.example.bridge.PING") == 1);
  void* tb = td_bridge_next_broadcast(h1, &ping, 0);
  CHECK(tb != NULL);
  CHECK(td_task_state(tb) == TD_TASK_STATE_PENDING);
  TdString ping_copy = make_td_string("com.example.bridge.PING");
  CHECK(td_bridge_lookup(h1, TD_EVENT_BROADCAST, &ping_copy) == tb);
  TdString other = make_td_string("com.example.bridge.PONG");
  CHECK(td_bridge_lookup(h1, TD_EVENT_BROADCAST, &other) == NULL);
  // 空动作 / NULL 动作不匹配任何广播（设计稿 §5.1）。
  TdString empty = make_td_string("");
  CHECK(td_bridge_lookup(h1, TD_EVENT_BROADCAST, &empty) == NULL);
  CHECK(td_bridge_lookup(h1, TD_EVENT_BROADCAST, NULL) == NULL);

  // B. 重复登记：同一事件两次调用得两个独立条目（S4-E5：同一任务两
  //    次等待是两个独立等待者，本项先验条目独立）。lookup 只返首条；
  //    摘掉首条的任务后，次条仍查得到——证明是两条独立条目。
  void* d1 = td_bridge_next_key_down(h1, 0);
  void* d2 = td_bridge_next_key_down(h1, 0);
  CHECK(d1 != NULL && d2 != NULL && d1 != d2);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == t1);
  td_bridge_remove_task(t1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == d1);
  td_bridge_remove_task(d1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == d2);
  td_bridge_remove_task(d2);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_bridge_remove_task(d2);  // 未登记时无操作，不崩

  // C. 表满：填满 32 条后新桥调用的任务立即失败（错误码 1），不 panic；
  //    表满打日志 "bridge table full"（main 末尾的日志断言核对）。
  td_test_reset_bridge();
  void* fill[32];
  for (int i = 0; i < 32; ++i) {
    fill[i] = td_bridge_next_key_down(h1, 0);
    CHECK(fill[i] != NULL);
    CHECK(td_task_state(fill[i]) == TD_TASK_STATE_PENDING);
  }
  void* extra = td_bridge_next_key_down(h1, 0);
  CHECK(extra != NULL);
  CHECK(td_task_state(extra) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(extra) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == fill[0]);
  // 表满也挡直接登记（td_bridge_register 返 0）。
  void* rt = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_KEY_UP, NULL, rt,
                           TD_BRIDGE_RESULT_INT, 0, 0, 0) == 0);
  td_test_reset_bridge();
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  // 复位后登记恢复。
  CHECK(td_bridge_register(h1, TD_EVENT_KEY_UP, NULL, rt,
                           TD_BRIDGE_RESULT_INT, 0, 0, 0) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_UP, NULL) == rt);
  td_bridge_remove_task(rt);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_UP, NULL) == NULL);

  // D. 未注册动作：下一次广播("未注册动作") 的任务立即失败（错误码 1），
  //    表里不留条目。
  TdString unreg = make_td_string("com.example.bridge.UNREGISTERED");
  void* ub = td_bridge_next_broadcast(h1, &unreg, 0);
  CHECK(ub != NULL);
  CHECK(td_task_state(ub) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(ub) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_BROADCAST, &unreg) == NULL);

  // E. 句柄为 NULL：不建任务，返回 NULL（C9 同款）。
  CHECK(td_bridge_next_key_down(NULL, 0) == NULL);
  TdString ping2 = make_td_string("com.example.bridge.PING");
  CHECK(td_bridge_next_broadcast(NULL, &ping2, 0) == NULL);

  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_tasks();
}

// 第 4 阶段 E5：运行时桥结果构造器（设计稿 §3.2/§5.3；S4-E1 (a)；
// 布局冻结契约见 DEVIATIONS.md D-78）。
// 覆盖设计稿 §10 E5 行的四种结果：按键（int64 位模式）/ 触摸 / 广播 /
// 网页（文本指针位模式）；单字段结果走任务完成 + 等待者读取，对象结果
// 另直接读字段核对布局常量。
// D-INT-105：触摸结果的 x/y 是 整数（I32、4 字节），须按 int32 读；
// 旧 helper e5_result_i64（8 字节）读 @8 会把 x 与 y 拼成一个 int64，
// 断言值永远不对——已随本轮删掉。仍走 TD_TOUCH_RESULT_* 常量读回，
// 只改读宽。
static int32_t e5_result_i32(void* result, int off) {
  int32_t v = 0;
  memcpy(&v, (char*)result + off, sizeof(v));
  return v;
}

static void* e5_result_ptr(void* result, int off) {
  void* p = NULL;
  memcpy(&p, (char*)result + off, sizeof(p));
  return p;
}

static void test_bridge_result_constructors_e5(void) {
  td_test_reset_tasks();

  // A. 按键：td_bridge_result_key(25) 完成任务后等待者读到 25。
  void* kt = td_task_new_platform();
  void* kw = c9_suspend_ptr_waiter(kt);
  CHECK(td_bridge_result_key(0) == 0);  // 位模式即码本身，0 不特殊
  td_task_complete_with_result(kt, td_bridge_result_key(25));
  CHECK(td_task_state(kt) == TD_TASK_STATE_OK);
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == (void*)(intptr_t)25);
  CHECK(td_task_state(kw) == TD_TASK_STATE_OK);
  td_task_finish(kw);

  // B. 触摸：构造后读字段与传入一致；x/y 互换传入时字段跟着互换——
  //    若构造器把 x/y 写反，此断言失败（负面对照的一半：测试能区分 x 与 y）。
  void* tobj = td_bridge_result_touch(120, 340);
  CHECK(tobj != NULL);
  CHECK(*(void**)tobj == NULL);  // 虚表 NULL（D-78）
  CHECK(e5_result_i32(tobj, TD_TOUCH_RESULT_X_OFF) == 120);
  CHECK(e5_result_i32(tobj, TD_TOUCH_RESULT_Y_OFF) == 340);
  // 经任务完成 + 等待者读取：等待者拿到同一份对象，字段仍正确。
  void* tt = td_task_new_platform();
  void* tw = c9_suspend_ptr_waiter(tt);
  td_task_complete_with_result(tt, (int64_t)(intptr_t)tobj);
  CHECK(td_task_state(tt) == TD_TASK_STATE_OK);
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == tobj);
  CHECK(e5_result_i32(g_c9_wait_result, TD_TOUCH_RESULT_X_OFF) == 120);
  CHECK(e5_result_i32(g_c9_wait_result, TD_TOUCH_RESULT_Y_OFF) == 340);
  CHECK(td_task_state(tw) == TD_TASK_STATE_OK);
  td_task_finish(tw);
  void* tobj_swapped = td_bridge_result_touch(340, 120);
  CHECK(e5_result_i32(tobj_swapped, TD_TOUCH_RESULT_X_OFF) == 340);
  CHECK(e5_result_i32(tobj_swapped, TD_TOUCH_RESULT_Y_OFF) == 120);

  // C. 广播：动作正确（指针与传入同一份 + 内容比对）、.意图 指针与
  //    事件载荷同一份（指针相等断言）。
  TdString* action = td_string_from_cstr("com.example.bridge.PING", -1);
  static char intent_obj;
  void* intent = &intent_obj;
  void* bobj = td_bridge_result_broadcast(action, intent);
  CHECK(bobj != NULL);
  CHECK(*(void**)bobj == NULL);  // 虚表 NULL（D-78）
  CHECK(e5_result_ptr(bobj, TD_BROADCAST_RESULT_ACTION_OFF) == action);
  CHECK(e5_result_ptr(bobj, TD_BROADCAST_RESULT_INTENT_OFF) == intent);
  TdString ping_copy = make_td_string("com.example.bridge.PING");
  CHECK(td_string_eq((const TdString*)e5_result_ptr(
                         bobj, TD_BROADCAST_RESULT_ACTION_OFF),
                     &ping_copy) == 1);
  void* bt = td_task_new_platform();
  void* bw = c9_suspend_ptr_waiter(bt);
  td_task_complete_with_result(bt, (int64_t)(intptr_t)bobj);
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == bobj);
  CHECK(e5_result_ptr(g_c9_wait_result,
                      TD_BROADCAST_RESULT_INTENT_OFF) == intent);
  CHECK(td_task_state(bw) == TD_TASK_STATE_OK);
  td_task_finish(bw);

  // D. 网页：结果位模式即网址指针，等待者读到的文本内容正确
  //    （td_string_eq 内容比对，不只指针相等）。
  TdString* url = td_string_from_cstr("https://example.com/bridge", -1);
  CHECK(td_bridge_result_page(url) == (int64_t)(intptr_t)url);
  void* pt = td_task_new_platform();
  void* pw = c9_suspend_ptr_waiter(pt);
  td_task_complete_with_result(pt, td_bridge_result_page(url));
  CHECK(td_task_state(pt) == TD_TASK_STATE_OK);
  td_task_drain_ui_resumes();
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == url);
  TdString url_copy = make_td_string("https://example.com/bridge");
  CHECK(td_string_eq((const TdString*)g_c9_wait_result, &url_copy) == 1);
  CHECK(td_task_state(pw) == TD_TASK_STATE_OK);
  td_task_finish(pw);

  td_test_reset_tasks();
}

// D-INT-105：触摸结果须按编译器可见布局构造——整数 是 I32（4 字节），
// 编译器布局为 x @8、y @12、对象大小 16（layout_for：偏移从 8 起、逐字
// 段 align_up + type_size_bytes）。旧实现按 int64 写 @8/@16（y @16、
// 大小 24），编译器在 #12 读到 x 的高 32 位、恒为 0，真机 V-E2 三次点
// 按全判“上区”（log ___133_7iuj.log：(187,1646) 与 (1069,2551) 均
// 应为下区）。本测试按字面偏移读 int32，不走 TD_TOUCH_RESULT_* 常量
// ——旧 E5 的常量读回断言是自证自销、盖不住此错，保留在上。
// 负面对照：Y_OFF 改回 16（或把写回 int64 @16），本测试恰好失败；
// 恢复后全过（2026-12-07 实测，见提交说明）。
static void test_bridge_touch_result_compiler_layout_dint105(void) {
  td_test_reset_tasks();

  void* tobj = td_bridge_result_touch(120, 340);
  CHECK(tobj != NULL);
  // 按编译器可见布局直接读（字面偏移，不走常量）：x @8、y @12。
  CHECK(*(int32_t*)((char*)tobj + 8) == 120);
  CHECK(*(int32_t*)((char*)tobj + 12) == 340);
  // 常量本身须与编译器布局一致（旧值 Y_OFF=16、SIZE=24 即错）。
  CHECK(TD_TOUCH_RESULT_X_OFF == 8);
  CHECK(TD_TOUCH_RESULT_Y_OFF == 12);
  CHECK(TD_TOUCH_RESULT_SIZE == 16);
  // x/y 互换传入时字段跟着互换（与 E5 的 B 节同款区分力）。
  void* tobj_swapped = td_bridge_result_touch(340, 120);
  CHECK(*(int32_t*)((char*)tobj_swapped + 8) == 340);
  CHECK(*(int32_t*)((char*)tobj_swapped + 12) == 120);

  td_test_reset_tasks();
}

// 第 4 阶段 E4：运行时 td_event_fire 挂接桥完成（设计稿 §5.4/§5.5；
// 决策 S4-E3 (a)、S4-E6 (a)；R-E1/R-E2）。
// 覆盖设计稿 §10 E4 行：有/无事件块两种；排空只在有完成时发生
// （无等待者的分发零变化）；完成分两段（恢复段内取消另一等待者）；
// 多等待者广播；四种结果经真实发火路径；失败事件本项不完成；
// 已终态任务跳过（§6.1 懒性防线）。
static int g_e4_tick;
static int g_e4_handler_tick;
static int g_e4_waiter_tick;

static int64_t e4_handler_consume(void* h, int64_t a0, int64_t a1,
                                  int64_t a2, int64_t a3, int64_t a4,
                                  int64_t a5, int64_t a6) {
  (void)h;
  (void)a0;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  g_e4_handler_tick = ++g_e4_tick;
  return 1;  // 消费（按键消费标志）
}

// 指针值等待者（c9_entry_wait_ptr 同款，另记恢复段的 tick，用于
// “事件块先跑、桥后完成”的顺序断言）。
static void* g_e4_awaited;
static void* g_e4_wait_result;
static int g_e4_wait_runs;

static void e4_entry_wait_ptr(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  ++g_e4_wait_runs;
  int64_t v = td_task_await_register(g_e4_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_e4_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_e4_waiter_tick = ++g_e4_tick;
  g_e4_wait_result = (void*)(intptr_t)v;
  td_task_complete(self);
}

// 恢复段内取消另一等待者的等待者（R-E2 的试金石）：恢复时取消
// g_e4_cancel_target（另一桥任务），并记下取消的返回值——两段分离
// 下目标在排空前已完成，取消应返回 0；若排空写进完成循环内，目标
// 尚挂起、取消返回 1，目标随后被跳过、永不完成。
static void* g_e4_cancel_target;
static int g_e4_cancel_ret;

static void e4_entry_wait_cancel(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  ++g_e4_wait_runs;
  int64_t v = td_task_await_register(g_e4_awaited, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_e4_awaited)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  if (g_e4_cancel_target != NULL)
    g_e4_cancel_ret = td_task_cancel(g_e4_cancel_target);
  g_e4_wait_result = (void*)(intptr_t)v;
  td_task_complete(self);
}

static void* e4_suspend_ptr_waiter(void* awaited, void (*entry)(void*)) {
  g_e4_awaited = awaited;
  g_e4_wait_result = NULL;
  g_e4_wait_runs = 0;
  g_e4_waiter_tick = 0;
  void* frame = c6_make_frame();
  void* w = td_task_new(frame, entry);
  entry(frame);  // 登记，挂起
  td_task_finish(w);
  return w;
}

// 第二槽等待者（多等待者广播用；与 c6_awaited2 同款——两个等待者
// 不能共用一组全局量，否则后挂起的等待者会改掉先挂起者的 awaited）。
static void* g_e4_awaited2;
static void* g_e4_wait_result2;
static int g_e4_wait_runs2;

static void e4_entry_wait_ptr2(void* frame) {
  void* self = c6_frame_ptr(frame, TD_TASK_FRAME_TASK);
  ++g_e4_wait_runs2;
  int64_t v = td_task_await_register(g_e4_awaited2, self);
  if (c6_frame_i32(frame, TD_TASK_FRAME_ERR_CODE) != 0) return;
  if (((char*)frame)[TD_TASK_FRAME_CANCELLED] != 0) return;
  if (!td_task_is_done(g_e4_awaited2)) {
    c6_frame_set_i32(frame, TD_TASK_FRAME_STATE, 1);
    return;
  }
  g_e4_wait_result2 = (void*)(intptr_t)v;
  td_task_complete(self);
}

static void* e4_suspend_ptr_waiter2(void* awaited) {
  g_e4_awaited2 = awaited;
  g_e4_wait_result2 = NULL;
  g_e4_wait_runs2 = 0;
  void* frame = c6_make_frame();
  void* w = td_task_new(frame, e4_entry_wait_ptr2);
  e4_entry_wait_ptr2(frame);  // 登记，挂起
  td_task_finish(w);
  return w;
}

static void test_bridge_event_fire_hookup_e4(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  int64_t key25[1] = {25};
  TdString cls = make_class_name("示例.应用.主窗口");

  // A. 有事件块 + 桥等待者：事件块先跑、桥后完成；返回值原样
  //    （按键消费标志 1 不受桥影响）；发火返回时等待者已同步恢复
  //    （UI 线程条件排空）。
  static char h1_obj;
  void* h1 = &h1_obj;
  g_e4_tick = 0;
  g_e4_handler_tick = 0;
  td_event_register(h1, &cls, TD_EVENT_KEY_DOWN,
                    (void*)e4_handler_consume);
  void* ka = td_bridge_next_key_down(h1, 0);
  void* kw = e4_suspend_ptr_waiter(ka, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  CHECK(td_event_fire(h1, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 1);
  CHECK(g_e4_handler_tick == 1);  // 事件块先跑
  CHECK(g_e4_waiter_tick == 2);   // 桥恢复段后跑
  CHECK(td_task_state(ka) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == (void*)(intptr_t)25);
  CHECK(td_task_state(kw) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(td_task_ui_queue_depth() == 0);
  td_task_finish(kw);

  // B. 无事件块 + 桥等待者：桥照常完成（挂接点在 best == NULL 的
  //    提前返回之外）；返回值 0（无订阅）。
  static char h2_obj;
  void* h2 = &h2_obj;
  void* kb = td_bridge_next_key_down(h2, 0);
  void* kbw = e4_suspend_ptr_waiter(kb, e4_entry_wait_ptr);
  CHECK(td_event_fire(h2, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(kb) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == (void*)(intptr_t)25);
  CHECK(td_task_state(kbw) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_task_finish(kbw);

  // C. 无等待者分发：行为零变化——返回值 0、排空不触发。先挂一个
  //    与事件无关的恢复（完成一平台任务、只入队），再发无等待者
  //    的事件：恢复仍在队列里（未被排空），等待者未再跑。
  static char h3_obj;
  void* h3 = &h3_obj;
  void* pb = td_task_new_platform();
  void* pw = c9_suspend_ptr_waiter(pb);
  CHECK(g_c9_wait_runs == 1);
  td_task_complete_with_result(pb, 77);
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(td_event_fire(h3, TD_EVENT_KEY_DOWN, NULL) == 0);
  CHECK(g_c9_wait_runs == 1);            // 未排空：等待者未再跑
  CHECK(td_task_ui_queue_depth() == 1);  // 恢复仍在队列里
  td_task_drain_ui_resumes();            // 清理：手动排空
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == (void*)(intptr_t)77);
  td_task_finish(pw);

  // D. 有等待者但本次事件不匹配（广播动作不同）：完成数为 0，
  //    不排空；等待者仍挂起、条目仍在。
  static char h4_obj;
  void* h4 = &h4_obj;
  TdString ping = make_td_string("com.example.bridge.PING");
  CHECK(td_receiver_register(h4, TD_EVENT_BROADCAST,
                             "com.example.bridge.PING") == 1);
  void* bw = td_bridge_next_broadcast(h4, &ping, 0);
  CHECK(td_task_state(bw) == TD_TASK_STATE_PENDING);
  void* pd = td_task_new_platform();
  void* pdw = c9_suspend_ptr_waiter(pd);
  td_task_complete_with_result(pd, 88);
  CHECK(td_task_ui_queue_depth() == 1);
  TdString pong = make_td_string("com.example.bridge.PONG");
  int64_t pong_vals[2] = {(int64_t)(intptr_t)&pong, 0};
  CHECK(td_event_fire(h4, TD_EVENT_BROADCAST,
                      make_pack(2, pong_vals)) == 0);
  CHECK(td_task_state(bw) == TD_TASK_STATE_PENDING);  // 未完成
  CHECK(td_bridge_lookup(h4, TD_EVENT_BROADCAST, &ping) == bw);
  CHECK(g_c9_wait_runs == 1);            // 未排空
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();            // 清理
  CHECK(g_c9_wait_runs == 2);
  td_task_finish(pdw);
  td_bridge_remove_task(bw);  // 清理：本次不测广播完成，摘掉条目
  CHECK(td_bridge_lookup(h4, TD_EVENT_BROADCAST, &ping) == NULL);

  // E. 恢复段内取消另一等待者（R-E2 两段分离的证据）：A、B 同等
  //    一次按键；A 的恢复段里取消 B。两段分离下 B 在排空前已完成
  //    ——取消返回 0（B 已终态），B 为 OK 态；若实现把排空写进完成
  //    循环内，A 完成即排空、恢复段取消时尚挂起的 B（返回 1），B
  //    随后被跳过、永不完成——本断言失败（负面对照）。
  //    注：任务原文“ B 不完成”是倒置的表述——按设计稿 §5.4 两段
  //    分离，快照的全部等待者在任何恢复段运行前已完成，故 B 完成；
  //    “不完成”恰是逐个完成逐个排空的错误实现的结果，见本节注释。
  static char h5_obj;
  void* h5 = &h5_obj;
  void* ta = td_bridge_next_key_down(h5, 0);
  void* tb = td_bridge_next_key_down(h5, 0);
  g_e4_cancel_target = tb;
  g_e4_cancel_ret = -1;
  void* aw = e4_suspend_ptr_waiter(ta, e4_entry_wait_cancel);
  CHECK(g_e4_wait_runs == 1);
  CHECK(td_event_fire(h5, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(g_e4_cancel_ret == 0);  // B 取消时已终态：取消无效
  CHECK(td_task_state(tb) == TD_TASK_STATE_OK);  // B 已完成，不受取消影响
  CHECK(td_task_state(ta) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == (void*)(intptr_t)25);
  CHECK(td_bridge_lookup(h5, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_task_finish(aw);

  // F. 多等待者广播（S4-E5）：同一事件两个等待者都完成，各得一份
  //    新的广播结果对象（指针不同、动作/意图字段相同）；只发一次事件。
  static char h6_obj;
  void* h6 = &h6_obj;
  TdString ping6 = make_td_string("com.example.bridge.PING2");
  CHECK(td_receiver_register(h6, TD_EVENT_BROADCAST,
                             "com.example.bridge.PING2") == 1);
  void* b1 = td_bridge_next_broadcast(h6, &ping6, 0);
  void* b2 = td_bridge_next_broadcast(h6, &ping6, 0);
  void* w1 = e4_suspend_ptr_waiter(b1, e4_entry_wait_ptr);
  void* w2 = e4_suspend_ptr_waiter2(b2);
  static char intent6_obj;
  void* intent6 = &intent6_obj;
  int64_t bvals[2] = {(int64_t)(intptr_t)&ping6, (int64_t)(intptr_t)intent6};
  CHECK(td_event_fire(h6, TD_EVENT_BROADCAST, make_pack(2, bvals)) == 0);
  CHECK(td_task_state(b1) == TD_TASK_STATE_OK);
  CHECK(td_task_state(b2) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_runs2 == 2);
  CHECK(g_e4_wait_result != NULL);
  CHECK(g_e4_wait_result2 != NULL);
  CHECK(g_e4_wait_result != g_e4_wait_result2);  // 各一份新对象
  CHECK(e5_result_ptr(g_e4_wait_result,
                      TD_BROADCAST_RESULT_ACTION_OFF) == &ping6);
  CHECK(e5_result_ptr(g_e4_wait_result2,
                      TD_BROADCAST_RESULT_ACTION_OFF) == &ping6);
  CHECK(e5_result_ptr(g_e4_wait_result,
                      TD_BROADCAST_RESULT_INTENT_OFF) == intent6);
  CHECK(e5_result_ptr(g_e4_wait_result2,
                      TD_BROADCAST_RESULT_INTENT_OFF) == intent6);
  CHECK(td_task_state(w1) == TD_TASK_STATE_OK);
  CHECK(td_task_state(w2) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h6, TD_EVENT_BROADCAST, &ping6) == NULL);
  td_task_finish(w1);
  td_task_finish(w2);

  // G. 触摸与网页结果经真实发火路径：触摸取 x/y 字段、网页取网址指针。
  static char h7_obj;
  void* h7 = &h7_obj;
  void* tt = td_bridge_next_touch_down(h7, 0);
  void* tw = e4_suspend_ptr_waiter(tt, e4_entry_wait_ptr);
  int64_t tvals[2] = {120, 340};
  CHECK(td_event_fire(h7, TD_EVENT_TOUCH_DOWN, make_pack(2, tvals)) == 0);
  CHECK(td_task_state(tt) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(e5_result_i32(g_e4_wait_result, TD_TOUCH_RESULT_X_OFF) == 120);
  CHECK(e5_result_i32(g_e4_wait_result, TD_TOUCH_RESULT_Y_OFF) == 340);
  CHECK(td_task_state(tw) == TD_TASK_STATE_OK);
  td_task_finish(tw);
  static char h8_obj;
  void* h8 = &h8_obj;
  TdString* url = td_string_from_cstr("https://example.com/bridge", -1);
  void* pt = td_bridge_next_page_finished(h8, 0);
  void* ptw = e4_suspend_ptr_waiter(pt, e4_entry_wait_ptr);
  int64_t pvals[1] = {(int64_t)(intptr_t)url};
  CHECK(td_event_fire(h8, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, pvals)) == 0);
  CHECK(td_task_state(pt) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == url);
  TdString url_copy = make_td_string("https://example.com/bridge");
  CHECK(td_string_eq((const TdString*)g_e4_wait_result, &url_copy) == 1);
  CHECK(td_task_state(ptw) == TD_TASK_STATE_OK);
  td_task_finish(ptw);

  // H. 失败事件完成（E7 成对事件，接替本项旧断言“失败事件本项不
  //    完成”）：等网页加载完毕的任务收到网页加载失败（11）时以失
  //    败完成——错误码 = 事件自带的错误码（-2，原样透传，R-E7，
  //    非通用码 1），错误信息 = 事件描述；条目摘除；随后加载完毕
  //    到达时任务已终态，不再完成（仍为 FAILED）。
  void* pf = td_bridge_next_page_finished(h8, 0);
  TdString* edesc = td_string_from_cstr("net::ERR_NAME_NOT_RESOLVED", -1);
  int64_t evals[3] = {(int64_t)(intptr_t)url, -2,
                      (int64_t)(intptr_t)edesc};
  CHECK(td_event_fire(h8, TD_EVENT_PAGE_ERROR,
                      make_pack(3, evals)) == 0);
  CHECK(td_task_state(pf) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(pf) == -2);
  CHECK(td_task_error_message(pf) == edesc);
  CHECK(td_bridge_lookup(h8, TD_EVENT_PAGE_FINISHED, NULL) == NULL);
  CHECK(td_event_fire(h8, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, pvals)) == 0);
  CHECK(td_task_state(pf) == TD_TASK_STATE_FAILED);  // 已终态，不再完成
  CHECK(td_task_error_code(pf) == -2);
  CHECK(td_bridge_lookup(h8, TD_EVENT_PAGE_FINISHED, NULL) == NULL);

  // I. 已终态任务跳过（§6.1 懒性防线 + E6 终态摘除）：先取消桥任
  //    务——E6 已接线，取消即终态摘除，条目取消后立即不在表里
  //    （“取消后立即查表”是 E6 负面对照的靶点）；再发火——任务不
  //    完成、表里无残留；完成数为 0，故不排空（无关恢复仍在队列
  //    里）。发火时跳过已终态任务是第二层防线（防取消与发火竞态），
  //    本节的发火断言仍覆盖它。
  static char h9_obj;
  void* h9 = &h9_obj;
  void* kx = td_bridge_next_key_down(h9, 0);
  CHECK(td_task_cancel(kx) == 1);
  CHECK(td_task_state(kx) == TD_TASK_STATE_CANCELLED);
  CHECK(td_bridge_lookup(h9, TD_EVENT_KEY_DOWN, NULL) == NULL);
  void* px = td_task_new_platform();
  void* pxw = c9_suspend_ptr_waiter(px);
  td_task_complete_with_result(px, 55);
  CHECK(td_task_ui_queue_depth() == 1);
  CHECK(td_event_fire(h9, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(kx) == TD_TASK_STATE_CANCELLED);  // 未被完成
  CHECK(td_bridge_lookup(h9, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(g_c9_wait_runs == 1);            // 未排空
  CHECK(td_task_ui_queue_depth() == 1);
  td_task_drain_ui_resumes();            // 清理
  CHECK(g_c9_wait_runs == 2);
  CHECK(g_c9_wait_result == (void*)(intptr_t)55);
  td_task_finish(pxw);

  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_tasks();
}

// 第 4 阶段 E6：运行时桥取消摘除与销毁失败（设计稿 §6.1/§6.3；
// 决策 S4-E4 (a)；取消语义 S4-C1）。
// 覆盖设计稿 §10 E6 行：终态/取消时摘除桥条目；销毁时挂起的桥等
// 待者以通用码 1 失败。语义确认（设计稿 §5.4 为准，两段分离）：
// 快照的全部等待者在任何恢复段运行前已完成——恢复段内取消另一等
// 待者时，被取消者已是 OK 态、取消返回假（0），见 E4 第 E 节，
// 本项不推翻、只复用其取消返回值形态。
static void test_bridge_cancel_destroy_e6(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  int64_t key25[1] = {25};

  // A. 取消后发火：取消即终态摘除——取消后立即查表已无条目；再发
  //    火，任务不完成（仍为已取消）、表空；随后同一事件重新订阅仍
  //    能正常完成（表未泄漏、槽位已释放）。
  static char h1_obj;
  void* h1 = &h1_obj;
  void* ka = td_bridge_next_key_down(h1, 0);
  CHECK(ka != NULL);
  CHECK(td_task_state(ka) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == ka);
  CHECK(td_task_cancel(ka) == 1);  // 挂起中取消返真
  CHECK(td_task_state(ka) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(ka) == TD_TASK_CANCELLED);
  // 取消后立即查表：条目已摘除（E6 负面对照的靶点——删掉终态摘除
  // 分支后本断言失败；只断言“发火无完成”不够，发火时懒性防线会
  // 让它仍过）。
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(td_event_fire(h1, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(ka) == TD_TASK_STATE_CANCELLED);  // 未被完成
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  void* ka2 = td_bridge_next_key_down(h1, 0);
  void* ka2w = e4_suspend_ptr_waiter(ka2, e4_entry_wait_ptr);
  CHECK(td_event_fire(h1, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(ka2) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == (void*)(intptr_t)25);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_task_finish(ka2w);

  // B. 取消返回值：挂起中取消返真（A 节已验）；已终态（已完成/
  //    已取消）再取消返假（S4-C1 (b1)+(c1)）。完成经终态转移时条
  //    目亦摘除（不只取消路径）。
  void* kb = td_bridge_next_key_down(h1, 0);
  td_task_complete_with_result(kb, 25);
  CHECK(td_task_state(kb) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(td_task_cancel(kb) == 0);  // 已完成再取消返假
  CHECK(td_task_state(kb) == TD_TASK_STATE_OK);
  void* kc = td_bridge_next_key_down(h1, 0);
  CHECK(td_task_cancel(kc) == 1);
  CHECK(td_task_cancel(kc) == 0);  // 已取消再取消返假
  CHECK(td_task_state(kc) == TD_TASK_STATE_CANCELLED);

  // C. 取消后 `等待` 传播（C7 第 K 节形态）：等待者挂起后，被等
  //    的桥任务被取消 → 等待者以已取消完成（取消码 -1），`等待`
  //    后代码不执行。
  void* kd = td_bridge_next_key_down(h1, 0);
  void* kw = e4_suspend_ptr_waiter(kd, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  CHECK(td_task_state(kd) == TD_TASK_STATE_PENDING);
  CHECK(td_task_cancel(kd) == 1);
  CHECK(td_task_state(kd) == TD_TASK_STATE_CANCELLED);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(td_task_ui_queue_depth() == 1);  // 取消只入队、不内联恢复
  td_task_drain_ui_resumes();
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == NULL);  // `等待` 后代码未执行
  CHECK(td_task_state(kw) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(kw) == TD_TASK_CANCELLED);
  CHECK(td_task_cancel(kw) == 0);  // 重复取消返假
  td_task_finish(kw);

  // D. 销毁后等待者失败（§6.3；B2-1/B2-2 (a)）：生产路径装配——
  //    td_activity_init 装 fake jobject 为当前实例（存的是
  //    NewGlobalRef 结果，输入 + 0x1000），td_set_activity_handle
  //    装原生实例指针；销毁传 fake jobject（fresh local ref 同款），
  //    与 handle 是两个不同的指针值。当前实例销毁 → 该 handle 的
  //    全部等待者以通用码 1 失败并摘除（旧形态：jobject 直通
  //    td_bridge_fail_handle，两域永不相等，等待者永不失败——
  //    本节即其负面对照）；其它 handle 的等待者不受影响；重复销毁
  //    无操作；非当前 jobject 销毁不误杀、不清 handle。
  //    （B2-0 探针：旧代码下本节装配的等待者仍为 PENDING、handle
  //    未清；见设计稿附录 C.2。）
  setup_fake_jni();
  td_test_reset_jni();
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_activity();
  void* env = g_fake_jni_env_obj;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  CHECK(td_activity_jobject() ==
        (void*)((uintptr_t)FAKE_ACTIVITY_OBJ + 0x1000));
  static char h2_obj;
  void* h2 = &h2_obj;
  static char h3_obj;
  void* h3 = &h3_obj;
  td_set_activity_handle(h2);
  void* d1 = td_bridge_next_key_down(h2, 0);
  void* d2 = td_bridge_next_key_up(h2, 0);
  void* d3 = td_bridge_next_key_down(h3, 0);
  CHECK(td_task_state(d1) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(d2) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(d3) == TD_TASK_STATE_PENDING);
  CHECK(td_activity_handle() == h2);
  td_activity_destroy(NULL, NULL, FAKE_ACTIVITY_OBJ);
  CHECK(td_task_state(d1) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d1) == 1);
  CHECK(td_task_state(d2) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(d2) == 1);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_UP, NULL) == NULL);
  CHECK(td_task_state(d3) == TD_TASK_STATE_PENDING);  // 其它 handle 不受影响
  CHECK(td_bridge_lookup(h3, TD_EVENT_KEY_DOWN, NULL) == d3);
  CHECK(td_activity_handle() == NULL);  // 当前实例销毁清 handle
  td_activity_destroy(NULL, NULL, FAKE_ACTIVITY_OBJ);  // 重复销毁无操作
  CHECK(td_task_state(d3) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h3, TD_EVENT_KEY_DOWN, NULL) == d3);
  // 非当前 jobject 销毁：不误杀、不清 handle。重装当前实例与 handle。
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  td_set_activity_handle(h2);
  td_activity_destroy(NULL, NULL, FAKE_ACTIVITY_OBJ2);
  CHECK(td_task_state(d3) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h3, TD_EVENT_KEY_DOWN, NULL) == d3);
  CHECK(td_activity_handle() == h2);
  td_bridge_remove_task(d3);  // 清理
  CHECK(td_bridge_lookup(h3, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_test_reset_activity();

  // E. 裸调用不报错（§6.3）：桥方法调用后不 `等待`，事件到达时
  //    任务照常完成并摘除，无泄漏、无报错；再发一次同事件，无等
  //    待者时静默（返回值 0），表仍空。
  void* e1 = td_bridge_next_key_down(h1, 0);
  CHECK(td_task_state(e1) == TD_TASK_STATE_PENDING);
  CHECK(td_event_fire(h1, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(e1) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);
  CHECK(td_event_fire(h1, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);

  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_tasks();
}

// 第 4 阶段 E7：运行时桥成对事件（设计稿 §5.5；§12 R-E7；决策 S4-E2）。
// 覆盖设计稿 §10 E7 行：网页加载失败 → 等加载的任务失败（错误码 =
// 事件自带码，原样透传，不映射；错误信息 = 事件描述）；成功与失败
// 到达时条目都摘除（一次性）；其余事件无失败配对；失败事件到达时
// 同一事件的事件块仍先跑（§5.4 顺序不变）。
//
// 失败事件的事件块（顺序断言用）：跑时桥尚未完成等待者，任务仍挂起。
static void* g_e7_handler_task;
static int g_e7_handler_saw_pending;

static int64_t e7_handler_page_error(void* h, int64_t a0, int64_t a1,
                                     int64_t a2, int64_t a3, int64_t a4,
                                     int64_t a5, int64_t a6) {
  (void)h;
  (void)a0;
  (void)a1;
  (void)a2;
  (void)a3;
  (void)a4;
  (void)a5;
  (void)a6;
  g_e7_handler_saw_pending =
      (g_e7_handler_task != NULL &&
       td_task_state(g_e7_handler_task) == TD_TASK_STATE_PENDING);
  return 0;
}

static void test_bridge_paired_events_e7(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  TdString* url = td_string_from_cstr("https://example.com/bridge", -1);
  TdString* desc = td_string_from_cstr("net::ERR_NAME_NOT_RESOLVED", -1);
  int64_t pvals[1] = {(int64_t)(intptr_t)url};
  int64_t evals[3] = {(int64_t)(intptr_t)url, -2,
                      (int64_t)(intptr_t)desc};

  // A. 加载失败路径：等加载完毕的任务收到加载失败（11）时以失败
  //    完成——错误码 = 事件自带的错误码（WebView 的 -2），错误信
  //    息 = 事件描述；等待者以同一错误失败（`等待` 后代码不执行）；
  //    条目摘除；随后加载完毕到达不再完成该任务（已终态）。
  static char h1_obj;
  void* h1 = &h1_obj;
  void* pf = td_bridge_next_page_finished(h1, 0);
  void* pfw = e4_suspend_ptr_waiter(pf, e4_entry_wait_ptr);
  CHECK(g_e4_wait_runs == 1);
  CHECK(td_event_fire(h1, TD_EVENT_PAGE_ERROR,
                      make_pack(3, evals)) == 0);
  CHECK(td_task_state(pf) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(pf) == -2);  // 事件自带码，非通用码 1
  CHECK(td_task_error_message(pf) == desc);
  TdString desc_copy = make_td_string("net::ERR_NAME_NOT_RESOLVED");
  CHECK(td_string_eq(td_task_error_message(pf), &desc_copy) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_FINISHED, NULL) == NULL);
  CHECK(g_e4_wait_runs == 2);  // 失败也计入完成数、触发排空
  CHECK(g_e4_wait_result == NULL);  // `等待` 后代码未执行
  CHECK(td_task_state(pfw) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(pfw) == -2);  // 等待者以同一错误失败
  td_task_finish(pfw);
  CHECK(td_event_fire(h1, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, pvals)) == 0);
  CHECK(td_task_state(pf) == TD_TASK_STATE_FAILED);  // 不再完成
  CHECK(td_task_error_code(pf) == -2);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_FINISHED, NULL) == NULL);

  // B. 成功路径不受影响（E4 的 G 节已覆盖，此处是 E7 的回归锚点——
  //    同一函数内失败与成功两条路都走）：加载完毕到达时任务 OK、
  //    网址正确。
  void* ps = td_bridge_next_page_finished(h1, 0);
  void* psw = e4_suspend_ptr_waiter(ps, e4_entry_wait_ptr);
  CHECK(td_event_fire(h1, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, pvals)) == 0);
  CHECK(td_task_state(ps) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_runs == 2);
  CHECK(g_e4_wait_result == url);
  CHECK(td_task_state(psw) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_FINISHED, NULL) == NULL);
  td_task_finish(psw);

  // C. 失败后重订阅：失败摘除后，同一调用方重新
  //    下一次网页加载完毕() 可正常登记并在下一次成功到达时完成
  //    （槽位已释放）。
  void* pr = td_bridge_next_page_finished(h1, 0);
  CHECK(td_task_state(pr) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_FINISHED, NULL) == pr);
  void* prw = e4_suspend_ptr_waiter(pr, e4_entry_wait_ptr);
  CHECK(td_event_fire(h1, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, pvals)) == 0);
  CHECK(td_task_state(pr) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_result == url);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_FINISHED, NULL) == NULL);
  td_task_finish(prw);

  // D. 其它事件无失败配对：等按键的任务收到网页加载失败事件时不
  //    受影响（仍挂起、条目仍在）；随后按键到达照常完成。
  static char h2_obj;
  void* h2 = &h2_obj;
  void* ka = td_bridge_next_key_down(h2, 0);
  void* kaw = e4_suspend_ptr_waiter(ka, e4_entry_wait_ptr);
  CHECK(td_event_fire(h2, TD_EVENT_PAGE_ERROR,
                      make_pack(3, evals)) == 0);
  CHECK(td_task_state(ka) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == ka);
  int64_t key25[1] = {25};
  CHECK(td_event_fire(h2, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(ka) == TD_TASK_STATE_OK);
  CHECK(g_e4_wait_result == (void*)(intptr_t)25);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_task_finish(kaw);

  // E. 失败事件到达时同一事件的事件块仍先跑（§5.4 顺序不变）：
  //    事件块跑时桥尚未完成等待者（任务仍挂起）；事件块跑完后桥
  //    以失败完成等待者；事件块的返回值原样返回。
  static char h3_obj;
  void* h3 = &h3_obj;
  TdString cls = make_class_name("示例.应用.主窗口");
  td_event_register(h3, &cls, TD_EVENT_PAGE_ERROR,
                    (void*)e7_handler_page_error);
  void* pe = td_bridge_next_page_finished(h3, 0);
  g_e7_handler_task = pe;
  g_e7_handler_saw_pending = 0;
  void* pew = e4_suspend_ptr_waiter(pe, e4_entry_wait_ptr);
  CHECK(td_event_fire(h3, TD_EVENT_PAGE_ERROR,
                      make_pack(3, evals)) == 0);
  CHECK(g_e7_handler_saw_pending == 1);  // 事件块先跑
  CHECK(td_task_state(pe) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(pe) == -2);
  CHECK(td_task_error_message(pe) == desc);
  CHECK(td_bridge_lookup(h3, TD_EVENT_PAGE_FINISHED, NULL) == NULL);
  CHECK(td_task_state(pew) == TD_TASK_STATE_FAILED);
  td_task_finish(pew);
  g_e7_handler_task = NULL;

  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_tasks();
}

// --- 桥第二批 B2-E3：桥表扩展——filter_int 与 alt_success_event，
// td_bridge_complete 三类匹配（广播字符串 / 请求码相等 / 进度阈值
// ≥）+ 第二成功事件。匹配本身用既有种别 INT 验证（结果位模式即
// pack[0]）；新种别 5/6/7 的结果构造是 B2-E5 的事。---
static void test_bridge_batch2_table_e3(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  TdString* url = td_string_from_cstr("https://example.com/bridge2", -1);
  TdString* desc = td_string_from_cstr("net::ERR_NAME_NOT_RESOLVED", -1);

  // A. 请求码匹配：事件 3 的条目只响应 filter_int 相等的请求码；
  //    失配时条目保留、任务仍挂起；匹配的条目完成并摘除。
  static char h1_obj;
  void* h1 = &h1_obj;
  void* t7 = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_ACTIVITY_RESULT, NULL, t7,
                           TD_BRIDGE_RESULT_INT, 0, 7, 0) == 1);
  void* t8 = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_ACTIVITY_RESULT, NULL, t8,
                           TD_BRIDGE_RESULT_INT, 0, 8, 0) == 1);
  int64_t miss[4] = {9, -1, 0, 0};
  CHECK(td_event_fire(h1, TD_EVENT_ACTIVITY_RESULT,
                      make_pack(4, miss)) == 0);
  CHECK(td_task_state(t7) == TD_TASK_STATE_PENDING);
  CHECK(td_task_state(t8) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == t7);
  int64_t hit7[4] = {7, -1, 0, 0};
  CHECK(td_event_fire(h1, TD_EVENT_ACTIVITY_RESULT,
                      make_pack(4, hit7)) == 0);
  CHECK(td_task_state(t7) == TD_TASK_STATE_OK);
  CHECK(td_task_state(t8) == TD_TASK_STATE_PENDING);
  int64_t hit8[4] = {8, 0, 0, 0};
  CHECK(td_event_fire(h1, TD_EVENT_ACTIVITY_RESULT,
                      make_pack(4, hit8)) == 0);
  CHECK(td_task_state(t8) == TD_TASK_STATE_OK);

  // B. 进度阈值：事件 12 的条目只在到来的进度 ≥ filter_int 时完成；
  //    未达时条目保留、任务仍挂起；边界值（== 阈值）即完成。
  static char h2_obj;
  void* h2 = &h2_obj;
  void* p50 = td_task_new_platform();
  CHECK(td_bridge_register(h2, TD_EVENT_PAGE_PROGRESS, NULL, p50,
                           TD_BRIDGE_RESULT_INT, 0, 50, 0) == 1);
  int64_t low[2] = {(int64_t)(intptr_t)url, 30};
  CHECK(td_event_fire(h2, TD_EVENT_PAGE_PROGRESS,
                      make_pack(2, low)) == 0);
  CHECK(td_task_state(p50) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h2, TD_EVENT_PAGE_PROGRESS, NULL) == p50);
  int64_t edge[2] = {(int64_t)(intptr_t)url, 50};
  CHECK(td_event_fire(h2, TD_EVENT_PAGE_PROGRESS,
                      make_pack(2, edge)) == 0);
  CHECK(td_task_state(p50) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h2, TD_EVENT_PAGE_PROGRESS, NULL) == NULL);
  void* p60 = td_task_new_platform();
  CHECK(td_bridge_register(h2, TD_EVENT_PAGE_PROGRESS, NULL, p60,
                           TD_BRIDGE_RESULT_INT, 0, 50, 0) == 1);
  int64_t high[2] = {(int64_t)(intptr_t)url, 100};
  CHECK(td_event_fire(h2, TD_EVENT_PAGE_PROGRESS,
                      make_pack(2, high)) == 0);
  CHECK(td_task_state(p60) == TD_TASK_STATE_OK);

  // C. 完毕配对：事件 12 的条目以 alt_success_event = 10 登记时，
  //    网页加载完毕（10）到达即完成（不论当前进度），条目摘除。
  static char h3_obj;
  void* h3 = &h3_obj;
  void* pc = td_task_new_platform();
  CHECK(td_bridge_register(h3, TD_EVENT_PAGE_PROGRESS, NULL, pc,
                           TD_BRIDGE_RESULT_INT, 0, 50,
                           TD_EVENT_PAGE_FINISHED) == 1);
  int64_t fin[1] = {(int64_t)(intptr_t)url};
  CHECK(td_event_fire(h3, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, fin)) == 0);
  CHECK(td_task_state(pc) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h3, TD_EVENT_PAGE_PROGRESS, NULL) == NULL);

  // D. 失败配对：事件 12 的条目以 fail_event = 11 登记时，网页加载
  //    失败（11）到达即以事件错误码失败（原样透传），条目摘除；失
  //    败到达不做阈值过滤（进度未达也失败，与 E7 同款）。
  static char h4_obj;
  void* h4 = &h4_obj;
  void* pf = td_task_new_platform();
  CHECK(td_bridge_register(h4, TD_EVENT_PAGE_PROGRESS, NULL, pf,
                           TD_BRIDGE_RESULT_INT, TD_EVENT_PAGE_ERROR, 50,
                           0) == 1);
  int64_t evals[3] = {(int64_t)(intptr_t)url, -2,
                      (int64_t)(intptr_t)desc};
  CHECK(td_event_fire(h4, TD_EVENT_PAGE_ERROR,
                      make_pack(3, evals)) == 0);
  CHECK(td_task_state(pf) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(pf) == -2);
  CHECK(td_task_error_message(pf) == desc);
  CHECK(td_bridge_lookup(h4, TD_EVENT_PAGE_PROGRESS, NULL) == NULL);
}

// --- 桥第二批 B2-E4：4 个新桥入口（设计稿 §5）。组合的四种路径、
// 悬浮窗直通登记、TTS 粘性立即完成与三种竞态中的两条可观测路径
// （(b) 登记与复查之间到达由复查前的任务状态守卫覆盖，见函数内注）、
// 进度越界即失败。结果构造值是 B2-E5 的事：此处只断言任务状态与
// 条目去留（新种别在 B2-E3 的 default 分支下以 result_bits = 0 完成，
// 状态为 OK）；TTS 的状态值走 INT 种别，可直接断言。---
static void test_bridge_batch2_entries_e4(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_tts();
  // test_request_table 的满表残留（PERMISSION 200–215，16 槽占满）
  // 是套件既定全局状态：组合发起须有空槽，故先清、末尾补回
  // （与权限 G5 的“补回满表残留”同款）。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    td_request_remove(TD_REQUEST_PERMISSION, 200 + i);
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  static char h1_obj;
  void* h1 = &h1_obj;

  // A. 组合——成功登记：fake JNI 就绪后发起成功，任务挂起，桥条目
  //    与请求表条目都在；结果到达（td_on_activity_result）后任务
  //    完成、两表条目都摘除。
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  CHECK(td_jni_cached_method(TD_JNI_CACHE_START_ACTIVITY_FOR_RESULT) !=
        NULL);
  void* t = td_bridge_next_activity_result(h1, FAKE_INTENT, 7, 0);
  CHECK(t != NULL);
  CHECK(td_task_state(t) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == t);
  void* lookup_handle = NULL;
  int32_t lookup_event = -1;
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 7, &lookup_handle,
                          &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == TD_EVENT_ACTIVITY_RESULT);
  td_on_activity_result(td_jni_env(), NULL, (int64_t)(intptr_t)h1, 7, -1,
                        FAKE_INTENT);
  CHECK(td_task_state(t) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == NULL);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 7, NULL, NULL) == 0);

  // B. 组合——占用守卫：同一请求码已有等待者时，后到者立即通用码 1
  //    失败、不发起、先到者的请求表条目不动、桥表无后到者条目。
  CHECK(td_request_register(TD_REQUEST_ACTIVITY_RESULT, 7, h1,
                            TD_EVENT_ACTIVITY_RESULT) == 1);
  int call_void_before = g_call_void_count;
  void* tb = td_bridge_next_activity_result(h1, FAKE_INTENT, 7, 0);
  CHECK(tb != NULL);
  CHECK(td_task_state(tb) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(tb) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == NULL);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 7, &lookup_handle,
                          &lookup_event) == 1);
  CHECK(lookup_handle == h1 && lookup_event == TD_EVENT_ACTIVITY_RESULT);
  CHECK(g_call_void_count == call_void_before);  // 未发起
  td_request_remove(TD_REQUEST_ACTIVITY_RESULT, 7);

  // C. 组合——发起失败：无 JNI 环境时发起失败，任务立即通用码 1
  //    失败、桥条目摘除（不发起、不留请求表条目）。
  td_test_reset_jni();
  void* tf = td_bridge_next_activity_result(h1, FAKE_INTENT, 8, 0);
  CHECK(tf != NULL);
  CHECK(td_task_state(tf) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(tf) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == NULL);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 8, NULL, NULL) == 0);

  // D. 组合——桥表满：32 槽占满时任务立即通用码 1 失败、不发起、
  //    不留请求表条目。
  for (int i = 0; i < TD_BRIDGE_TABLE_MAX; ++i) {
    void* filler = td_task_new_platform();
    CHECK(td_bridge_register(h1, TD_EVENT_KEY_DOWN, NULL, filler,
                             TD_BRIDGE_RESULT_INT, 0, 0, 0) == 1);
  }
  void* tm = td_bridge_next_activity_result(h1, FAKE_INTENT, 9, 0);
  CHECK(tm != NULL);
  CHECK(td_task_state(tm) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(tm) == 1);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 9, NULL, NULL) == 0);
  td_test_reset_bridge();

  // E. 悬浮窗触摸：直通登记；事件到达完成、条目摘除。
  void* to = td_bridge_next_overlay_touch(h1, 0);
  CHECK(to != NULL);
  CHECK(td_task_state(to) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_OVERLAY_TOUCH, NULL) == to);
  int64_t ov[3] = {0, 100, 200};
  CHECK(td_event_fire(h1, TD_EVENT_OVERLAY_TOUCH, make_pack(3, ov)) == 0);
  CHECK(td_task_state(to) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_OVERLAY_TOUCH, NULL) == NULL);

  // F. TTS 粘性 (a)：onInit 已在登记前到达 → 登记后复查即完成，
  //    值为状态；状态非 0 也完成（状态即结果）。(b) 登记与复查之间
  //    到达：分发路径已完成任务，复查前的任务状态守卫使复查不再
  //    完成一次（td_task_complete_with_result 本身亦有 PENDING 守卫）。
  //    注意 td_on_tts_init 在 env == NULL 时直接返回（不记 seen），
  //    故此处传 fake env（g_fake_jni_env_obj）。
  td_on_tts_init(g_fake_jni_env_obj, NULL, (int64_t)(intptr_t)h1, 0);
  void* tr = td_bridge_next_tts_ready(h1, 0);
  CHECK(tr != NULL);
  CHECK(td_task_state(tr) == TD_TASK_STATE_OK);
  void* w = td_task_new_platform();
  CHECK(td_task_await_register(tr, w) == 0);  // S4-C10 快速路径回值
  td_test_reset_tts();
  td_on_tts_init(g_fake_jni_env_obj, NULL, (int64_t)(intptr_t)h1, -1);
  void* tr2 = td_bridge_next_tts_ready(h1, 0);
  CHECK(td_task_state(tr2) == TD_TASK_STATE_OK);
  void* w2 = td_task_new_platform();
  CHECK(td_task_await_register(tr2, w2) == -1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_TTS_READY, NULL) == NULL);

  // G. TTS 粘性 (c)：登记时未到 → 挂起；事件到达完成、条目摘除。
  td_test_reset_tts();
  void* tr3 = td_bridge_next_tts_ready(h1, 0);
  CHECK(tr3 != NULL);
  CHECK(td_task_state(tr3) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_TTS_READY, NULL) == tr3);
  int64_t st[1] = {0};
  CHECK(td_event_fire(h1, TD_EVENT_TTS_READY, make_pack(1, st)) == 0);
  CHECK(td_task_state(tr3) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h1, TD_EVENT_TTS_READY, NULL) == NULL);

  // H. 进度：越界（-1 / 101）立即通用码 1 失败、不登记；边界
  //    0 / 100 正常登记挂起。
  void* pneg = td_bridge_next_page_progress(h1, -1, 0);
  CHECK(pneg != NULL);
  CHECK(td_task_state(pneg) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(pneg) == 1);
  void* p101 = td_bridge_next_page_progress(h1, 101, 0);
  CHECK(td_task_state(p101) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(p101) == 1);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_PROGRESS, NULL) == NULL);
  void* p0 = td_bridge_next_page_progress(h1, 0, 0);
  CHECK(p0 != NULL);
  CHECK(td_task_state(p0) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_PROGRESS, NULL) == p0);
  void* p100 = td_bridge_next_page_progress(h1, 100, 0);
  CHECK(td_task_state(p100) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_PAGE_PROGRESS, NULL) == p0);
  td_test_reset_bridge();
  // 补回 test_request_table 的满表残留，恢复进入本测试前的全局状态。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 200 + i, h1, 1) == 1);
}

// --- 桥第二批 B2-E6：超时计时器（设计稿 §9；S4-E16）。到时失败码
// -3、到时前不失败、取消后到时跳过、事件先到则超时跳过、线程懒建。
// 超时是下限保证，不早于 deadline 触发，测试不断言精确毫秒（只
// 断言“到时后已失败”与“到时前仍挂起”，留足余量）。---
static void test_bridge_batch2_timeout_e6(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_timer();
  static char h1_obj;
  void* h1 = &h1_obj;

  // A. 线程懒建：首个超时等待前未建，登记后已建。
  CHECK(td_test_timer_started() == 0);
  void* t0 = td_bridge_next_key_down(h1, 5000);
  CHECK(t0 != NULL);
  CHECK(td_task_state(t0) == TD_TASK_STATE_PENDING);
  CHECK(td_test_timer_started() == 1);
  td_task_cancel(t0);

  // B. 到时失败码 -3：100ms 超时，300ms 后任务以 TD_TASK_TIMEOUT
  //    失败，桥条目摘除。
  void* t1 = td_bridge_next_key_down(h1, 100);
  CHECK(td_task_state(t1) == TD_TASK_STATE_PENDING);
  usleep(300000);
  CHECK(td_task_state(t1) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(t1) == TD_TASK_TIMEOUT);
  CHECK(td_task_error_code(t1) == -3);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == NULL);

  // C. 到时前不失败：2000ms 超时，100ms 后仍挂起、条目仍在。
  void* t2 = td_bridge_next_key_down(h1, 2000);
  usleep(100000);
  CHECK(td_task_state(t2) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h1, TD_EVENT_KEY_DOWN, NULL) == t2);
  td_task_cancel(t2);

  // D. 取消后到时跳过：200ms 超时，立即取消，400ms 后仍是已取消
  //    态、不得见 -3。
  void* t3 = td_bridge_next_key_down(h1, 200);
  td_task_cancel(t3);
  CHECK(td_task_state(t3) == TD_TASK_STATE_CANCELLED);
  usleep(400000);
  CHECK(td_task_state(t3) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(t3) == TD_TASK_CANCELLED);

  // E. 事件先到则超时跳过：500ms 超时，50ms 后按键到达完成；再过
  //    600ms（已过 deadline）仍是完成态、不得见 -3。
  void* t4 = td_bridge_next_key_down(h1, 500);
  usleep(50000);
  int64_t key25[1] = {25};
  CHECK(td_event_fire(h1, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(t4) == TD_TASK_STATE_OK);
  usleep(600000);
  CHECK(td_task_state(t4) == TD_TASK_STATE_OK);

  // F. ≤ 0 = 无超时：deadline 0 的等待 300ms 后仍挂起。
  void* t5 = td_bridge_next_key_down(h1, 0);
  usleep(300000);
  CHECK(td_task_state(t5) == TD_TASK_STATE_PENDING);
  td_task_cancel(t5);
  td_test_reset_timer();
}

// --- 桥第二批 B2-E7：取消与销毁（设计稿 §10）。复用 E6（终态摘除、
// 发火时跳过已终态、td_on_destroy 修后路径）：事件 3 取消后结果到达
// 的懒性跳过；销毁后超时等待者的计时器条目到时跳过（不以 -3 失败）；
// 销毁后重订阅仍能正常工作。---
static void test_bridge_batch2_cancel_destroy_e7(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  td_test_reset_timer();
  td_test_reset_activity();
  static char h1_obj;
  void* h1 = &h1_obj;
  static char h2_obj;
  void* h2 = &h2_obj;

  // A. 事件 3 取消后结果到达：取消只取消等待任务，不取消已发起的
  //    活动——结果到达时请求表条目仍在，fire 照常、桥完成时任务已
  //    终态即跳过并摘除（此处取消时已摘除），任务仍为已取消，请求
  //    表条目由分发器摘除，不泄漏。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    td_request_remove(TD_REQUEST_PERMISSION, 200 + i);
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  void* ta = td_bridge_next_activity_result(h1, FAKE_INTENT, 7, 0);
  CHECK(ta != NULL);
  CHECK(td_task_state(ta) == TD_TASK_STATE_PENDING);
  CHECK(td_task_cancel(ta) == 1);
  CHECK(td_task_state(ta) == TD_TASK_STATE_CANCELLED);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == NULL);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 7, NULL, NULL) == 1);
  td_on_activity_result(td_jni_env(), NULL, (int64_t)(intptr_t)h1, 7, -1,
                        FAKE_INTENT);
  CHECK(td_task_state(ta) == TD_TASK_STATE_CANCELLED);
  CHECK(td_task_error_code(ta) == TD_TASK_CANCELLED);
  CHECK(td_bridge_lookup(h1, TD_EVENT_ACTIVITY_RESULT, NULL) == NULL);
  CHECK(td_request_lookup(TD_REQUEST_ACTIVITY_RESULT, 7, NULL, NULL) == 0);
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 200 + i, h1, 1) == 1);

  // B. 销毁后超时等待者：销毁即以通用码 1 失败、条目摘除；计时器
  //    条目不主动删，到时懒性跳过——400ms 后（已过 200ms deadline）
  //    仍是通用码 1 失败，不得见 -3。
  setup_fake_jni();
  td_test_reset_jni();
  void* env = g_fake_jni_env_obj;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);
  td_set_activity_handle(h2);
  void* tb = td_bridge_next_key_down(h2, 200);
  CHECK(tb != NULL);
  CHECK(td_task_state(tb) == TD_TASK_STATE_PENDING);
  td_activity_destroy(NULL, NULL, FAKE_ACTIVITY_OBJ);
  CHECK(td_task_state(tb) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(tb) == 1);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == NULL);
  usleep(400000);
  CHECK(td_task_state(tb) == TD_TASK_STATE_FAILED);
  CHECK(td_task_error_code(tb) == 1);
  td_test_reset_timer();

  // C. 销毁后重订阅：槽位已释放，同一事件重新订阅仍能正常完成。
  void* tc = td_bridge_next_key_down(h2, 0);
  CHECK(tc != NULL);
  CHECK(td_task_state(tc) == TD_TASK_STATE_PENDING);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == tc);
  int64_t key25[1] = {25};
  CHECK(td_event_fire(h2, TD_EVENT_KEY_DOWN, make_pack(1, key25)) == 0);
  CHECK(td_task_state(tc) == TD_TASK_STATE_OK);
  CHECK(td_bridge_lookup(h2, TD_EVENT_KEY_DOWN, NULL) == NULL);
  td_test_reset_activity();
}

// --- 桥第二批 B2-E5：3 个新结果构造器 + switch 接线（设计稿 §3.2）。
// 三种结果值正确；返回数据结果.意图 指针与事件载荷同一份；数据是
// 分发调用内 eager 拷成的 TdString（此处经组合端到端验证：
// td_on_activity_result 的 getData/toString 拷出内容为
// "content://x/y" 的新串，不是 raw jobject）。---
static void test_bridge_batch2_results_e5(void) {
  td_test_reset_tasks();
  td_test_reset_bridge();
  td_test_reset_receiver();
  static char h1_obj;
  void* h1 = &h1_obj;
  TdString* url = td_string_from_cstr("https://example.com/bridge2", -1);
  TdString* data = td_string_from_cstr("content://x/y", -1);
  static char intent_obj;
  void* intent = &intent_obj;

  // A. 直接构造：字段值与传入一致；互换传入时字段跟着互换（构造器
  //    写反字段即失败）；虚表 NULL。
  void* aobj = td_bridge_result_activity_result(7, -1, data, intent);
  CHECK(aobj != NULL);
  CHECK(*(void**)aobj == NULL);
  CHECK(e5_result_i32(aobj, TD_ACTIVITY_RESULT_REQUEST_CODE_OFF) == 7);
  CHECK(e5_result_i32(aobj, TD_ACTIVITY_RESULT_RESULT_CODE_OFF) == -1);
  CHECK(e5_result_ptr(aobj, TD_ACTIVITY_RESULT_DATA_OFF) == data);
  CHECK(e5_result_ptr(aobj, TD_ACTIVITY_RESULT_INTENT_OFF) == intent);
  void* aobj_swapped = td_bridge_result_activity_result(-1, 7, data, intent);
  CHECK(e5_result_i32(aobj_swapped, TD_ACTIVITY_RESULT_REQUEST_CODE_OFF) ==
        -1);
  CHECK(e5_result_i32(aobj_swapped, TD_ACTIVITY_RESULT_RESULT_CODE_OFF) == 7);
  void* oobj = td_bridge_result_overlay_touch(0, 100, 200);
  CHECK(oobj != NULL);
  CHECK(*(void**)oobj == NULL);
  CHECK(e5_result_i32(oobj, TD_OVERLAY_TOUCH_RESULT_ACTION_OFF) == 0);
  CHECK(e5_result_i32(oobj, TD_OVERLAY_TOUCH_RESULT_X_OFF) == 100);
  CHECK(e5_result_i32(oobj, TD_OVERLAY_TOUCH_RESULT_Y_OFF) == 200);
  void* oobj_swapped = td_bridge_result_overlay_touch(1, 200, 100);
  CHECK(e5_result_i32(oobj_swapped, TD_OVERLAY_TOUCH_RESULT_ACTION_OFF) == 1);
  CHECK(e5_result_i32(oobj_swapped, TD_OVERLAY_TOUCH_RESULT_X_OFF) == 200);
  CHECK(e5_result_i32(oobj_swapped, TD_OVERLAY_TOUCH_RESULT_Y_OFF) == 100);
  void* pobj = td_bridge_result_progress(url, 75);
  CHECK(pobj != NULL);
  CHECK(*(void**)pobj == NULL);
  CHECK(e5_result_ptr(pobj, TD_PROGRESS_RESULT_URL_OFF) == url);
  CHECK(e5_result_i32(pobj, TD_PROGRESS_RESULT_PROGRESS_OFF) == 75);

  // B. 经事件分发接线：登记种别 5/6/7 的条目、发火、任务完成、等待
  //    者读到的结果对象字段正确（S4-C10 快速路径回对象指针）。
  void* ta = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_ACTIVITY_RESULT, NULL, ta,
                           TD_BRIDGE_RESULT_ACTIVITY_RESULT, 0, 7, 0) == 1);
  int64_t avals[4] = {7, -1, (int64_t)(intptr_t)data,
                      (int64_t)(intptr_t)intent};
  CHECK(td_event_fire(h1, TD_EVENT_ACTIVITY_RESULT,
                      make_pack(4, avals)) == 0);
  CHECK(td_task_state(ta) == TD_TASK_STATE_OK);
  void* wa = td_task_new_platform();
  void* aobj2 = (void*)(intptr_t)td_task_await_register(ta, wa);
  CHECK(aobj2 != NULL);
  CHECK(e5_result_i32(aobj2, TD_ACTIVITY_RESULT_REQUEST_CODE_OFF) == 7);
  CHECK(e5_result_i32(aobj2, TD_ACTIVITY_RESULT_RESULT_CODE_OFF) == -1);
  CHECK(e5_result_ptr(aobj2, TD_ACTIVITY_RESULT_DATA_OFF) == data);
  CHECK(e5_result_ptr(aobj2, TD_ACTIVITY_RESULT_INTENT_OFF) == intent);

  void* to = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_OVERLAY_TOUCH, NULL, to,
                           TD_BRIDGE_RESULT_OVERLAY_TOUCH, 0, 0, 0) == 1);
  int64_t ovals[3] = {1, 300, 400};
  CHECK(td_event_fire(h1, TD_EVENT_OVERLAY_TOUCH,
                      make_pack(3, ovals)) == 0);
  CHECK(td_task_state(to) == TD_TASK_STATE_OK);
  void* wo = td_task_new_platform();
  void* oobj2 = (void*)(intptr_t)td_task_await_register(to, wo);
  CHECK(e5_result_i32(oobj2, TD_OVERLAY_TOUCH_RESULT_ACTION_OFF) == 1);
  CHECK(e5_result_i32(oobj2, TD_OVERLAY_TOUCH_RESULT_X_OFF) == 300);
  CHECK(e5_result_i32(oobj2, TD_OVERLAY_TOUCH_RESULT_Y_OFF) == 400);

  void* tp = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_PAGE_PROGRESS, NULL, tp,
                           TD_BRIDGE_RESULT_PROGRESS, TD_EVENT_PAGE_ERROR,
                           50, TD_EVENT_PAGE_FINISHED) == 1);
  int64_t pvals[2] = {(int64_t)(intptr_t)url, 75};
  CHECK(td_event_fire(h1, TD_EVENT_PAGE_PROGRESS,
                      make_pack(2, pvals)) == 0);
  CHECK(td_task_state(tp) == TD_TASK_STATE_OK);
  void* wp = td_task_new_platform();
  void* pobj2 = (void*)(intptr_t)td_task_await_register(tp, wp);
  CHECK(e5_result_ptr(pobj2, TD_PROGRESS_RESULT_URL_OFF) == url);
  CHECK(e5_result_i32(pobj2, TD_PROGRESS_RESULT_PROGRESS_OFF) == 75);

  // C. 完毕配对经接线：alt_success（事件 10）到达时进度填 100
  //    （网址取完毕事件 pack[0]）。
  void* tc = td_task_new_platform();
  CHECK(td_bridge_register(h1, TD_EVENT_PAGE_PROGRESS, NULL, tc,
                           TD_BRIDGE_RESULT_PROGRESS, TD_EVENT_PAGE_ERROR,
                           50, TD_EVENT_PAGE_FINISHED) == 1);
  int64_t fvals[1] = {(int64_t)(intptr_t)url};
  CHECK(td_event_fire(h1, TD_EVENT_PAGE_FINISHED,
                      make_pack(1, fvals)) == 0);
  CHECK(td_task_state(tc) == TD_TASK_STATE_OK);
  void* wc = td_task_new_platform();
  void* pobj3 = (void*)(intptr_t)td_task_await_register(tc, wc);
  CHECK(e5_result_ptr(pobj3, TD_PROGRESS_RESULT_URL_OFF) == url);
  CHECK(e5_result_i32(pobj3, TD_PROGRESS_RESULT_PROGRESS_OFF) == 100);

  // D. 组合端到端：fake JNI 下发起 + 结果到达；数据是分发时 eager
  //    拷成的 TdString（内容 "content://x/y"，不是 raw jobject），
  //    意图指针与发起时传入的同一份。
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    td_request_remove(TD_REQUEST_PERMISSION, 200 + i);
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  memset(&g_fake_callbacks, 0, sizeof(g_fake_callbacks));
  memset(&g_fake_activity, 0, sizeof(g_fake_activity));
  g_fake_activity.callbacks = &g_fake_callbacks;
  g_fake_activity.clazz = FAKE_ACTIVITY_OBJ;
  g_fake_activity.vm = &g_vm_obj;
  td_input_init(&g_fake_activity);
  CHECK(td_jni_env() != NULL);
  void* te = td_bridge_next_activity_result(h1, FAKE_INTENT, 7, 0);
  CHECK(te != NULL);
  CHECK(td_task_state(te) == TD_TASK_STATE_PENDING);
  td_on_activity_result(td_jni_env(), NULL, (int64_t)(intptr_t)h1, 7, -1,
                        FAKE_INTENT);
  CHECK(td_task_state(te) == TD_TASK_STATE_OK);
  void* we = td_task_new_platform();
  void* aobj3 = (void*)(intptr_t)td_task_await_register(te, we);
  CHECK(aobj3 != NULL);
  CHECK(e5_result_i32(aobj3, TD_ACTIVITY_RESULT_REQUEST_CODE_OFF) == 7);
  CHECK(e5_result_i32(aobj3, TD_ACTIVITY_RESULT_RESULT_CODE_OFF) == -1);
  const TdString* data3 =
      (const TdString*)e5_result_ptr(aobj3, TD_ACTIVITY_RESULT_DATA_OFF);
  CHECK(data3 != NULL && data3 != (const TdString*)FAKE_INTENT);
  CHECK(data3->data != NULL && strcmp(data3->data, "content://x/y") == 0);
  CHECK(e5_result_ptr(aobj3, TD_ACTIVITY_RESULT_INTENT_OFF) == FAKE_INTENT);
  for (int i = 0; i < TD_REQUEST_MAX; ++i)
    CHECK(td_request_register(TD_REQUEST_PERMISSION, 200 + i, h1, 1) == 1);
}

// S4-SF：唯一剩下的 debug native 入口 nativeOnDebugLog——
// 取 jstring → td_log 原样打行（DEX 侧诊断行的唯一日志出口，
// 走 android.util.Log 会断掉用户上传 test-log.txt 的工作流）。
// NULL env / NULL msg 早退不崩；取串后异常待处理时先 Describe
// 再 Clear、不打行（本仓铁律）。
static void test_dbg_log_native(void) {
  void* env;
  setup_fake_jni();
  td_test_reset_jni();
  g_exception_pending = 0;
  env = g_fake_jni_env_obj;
  CHECK(JNI_OnLoad(&g_vm_obj, NULL) == 0x00010006);
  CHECK(td_activity_init(env, FAKE_ACTIVITY_OBJ) == 1);

  // 正常路：诊断行原样进 log（main 末尾在 /tmp/td_runtime_test.log
  // 里断言 "dbg fps=60 frame_max=16 ms" 在场）。
  td_on_debug_log(env, NULL, FAKE_DBG_LOG_JSTR);
  CHECK(g_exception_pending == 0);
  // NULL 路：早退，不崩、不打行。
  td_on_debug_log(NULL, NULL, FAKE_DBG_LOG_JSTR);
  td_on_debug_log(env, NULL, NULL);
  CHECK(g_exception_pending == 0);
  // 异常路：取串后异常待处理 → Describe + Clear，不打行。
  {
    int describe_before = g_exception_describe_count;
    int clear_before = g_exception_clear_count;
    g_exception_pending = 1;
    td_on_debug_log(env, NULL, FAKE_DBG_LOG_JSTR);
    CHECK(g_exception_pending == 0);
    CHECK(g_exception_describe_count == describe_before + 1);
    CHECK(g_exception_clear_count == clear_before + 1);
  }
}

int main(void) {
  // Capture td_log (host: stderr) so the suite can assert every
  // startup/request step logged (D-INT-42 observability). The
  // marker lines below are the same lines the next device log must
  // show; a missing one here means a missing one on device.
  int errfd = dup(STDERR_FILENO);
  FILE* logf = freopen("/tmp/td_runtime_test.log", "w", stderr);
  (void)logf;
  test_dispatcher();
  test_jni_cache();
  test_input_pump();
  test_input_pump_w6();  // 第 3 段 W6：按键/触摸分发
  test_input_pump_motion_probe();  // D-INT-67：motion 探针 log
  test_native_window();  // D-INT-69：窗口生命周期 + 首帧绘制
  test_forwarders();
  test_permission_builtins();
  test_input_init_vm();
  test_device_loader_receiver_and_request();
  test_jni_env_deref();
  test_jni_env_attach();
  test_register_carrier_natives();
  test_template_forwarders();
  test_w6_forwarders();  // 第 3 段 W6：事件 10–18 分发
  test_w10_forwarder_handle_fallback();  // 第 3 段 W10：句柄回退
  test_register_natives_for_class();
  test_js_interface_hold();
  test_register_receiver_api34();
  test_receiver_unregister_on_destroy();
  test_receiver_unregister_owner();  // D-INT-64: 二次进入归属
  test_receiver_second_entry_broadcast();  // D-INT-106: 二次进入后广播走当前实例
  test_log_file_mirror();  // 第 2 件：测试日志镜像写文件
  test_activity_field_carrier();  // D-INT-66: 载体字段读写
  test_receiver_multi_action();  // 第 3 段 W6：多动作接收器
  test_receiver_static_and_dynamic_both_fire();  // 第 3 段 W9：静态+动态两路
  test_start_activity_for_result();  // 第 3 段 W6
  test_js_w6();  // 第 3 段 W6：JS per-app 接线
  test_request_table();
  test_exception_code();
  test_activity_carrier_init();  // D-INT-80: Activity 载体入口
  test_ui_handler_create_d75_h1();  // D-75 H1: Handler 创建与缓存
  test_ui_wake_d75_h2();  // D-75 H2: 唤醒分发（Handler.post / eventfd 回退）
  test_ui_wake_merge_d75_h3();  // D-75 H3: 合并协议 + tick 日志
  test_activity_carrier_dispatch();  // D-INT-80: dispatch 触摸/按键
  test_dispatch_subscribed_dint118();  // D-INT-118: 分发只看订阅，不看处理块 x0
  test_activity_carrier_destroy();  // D-INT-80: nativeOnDestroy
  test_activity_carrier_js_w83();  // D-INT-83: Activity 载体 JS 桥 + $code 类加载
  test_task_scheduler_c6();  // 第 4 阶段 C6：运行时调度器
  test_coro_cancel_error_c7();  // 第 4 阶段 C7：取消与错误传播
  test_string_eq_dint103();  // D-INT-103：文本 ==/!= 按内容比较
  test_coro_task_group_c8();  // 第 4 阶段 C8：任务组
  test_coro_permission_task_c9();  // 第 4 阶段 C9：权限任务形态
  test_coro_tts_task_c10();  // 第 4 阶段 C10：TTS 任务形态
  test_coro_notify_task_b1_1();  // 第 4 阶段 B1-1：通知任务形态
  test_coro_tts_stop_event_b1_2();  // 第 4 阶段 B1-2：语音朗读停止事件（事件块，19 号）
  test_coro_tts_stop_bridge_b1_3();  // 第 4 阶段 B1-3：语音朗读停止事件（桥方法）
  test_coro_task_registry_dint104();  // D-INT-104：登记表句柄命名空间 + TTS onStop
  test_coro_task_event_c13();  // 第 4 阶段 C13：任务事件通用转发
  test_bridge_waiter_table_e3();  // 第 4 阶段 E3：桥等待者表
  test_bridge_event_fire_hookup_e4();  // 第 4 阶段 E4：td_event_fire 挂接桥完成
  test_bridge_result_constructors_e5();  // 第 4 阶段 E5：桥结果构造器
  test_bridge_touch_result_compiler_layout_dint105();  // D-INT-105：触摸结果按编译器布局（x @8、y @12、大小 16）
  test_bridge_cancel_destroy_e6();  // 第 4 阶段 E6：桥取消摘除与销毁失败
  test_bridge_paired_events_e7();  // 第 4 阶段 E7：桥成对事件（网页加载失败 → 任务失败）
  test_bridge_batch2_table_e3();  // 桥第二批 B2-E3：桥表 filter_int/alt_success_event + 三类匹配
  test_bridge_batch2_entries_e4();  // 桥第二批 B2-E4：4 个新桥入口
  test_bridge_batch2_results_e5();  // 桥第二批 B2-E5：3 个新结果构造器 + switch 接线
  test_bridge_batch2_timeout_e6();  // 桥第二批 B2-E6：超时计时器
  test_bridge_batch2_cancel_destroy_e7();  // 桥第二批 B2-E7：取消与销毁
  test_dbg_log_native();  // S4-SF：nativeOnDebugLog 转发 td_log
  fflush(stderr);
  if (errfd >= 0) {
    dup2(errfd, STDERR_FILENO);
    close(errfd);
  }
  char logbuf[262144];  // E3：日志已超 64KB（桥表满行在尾部），须 128KB；
  // 第 4 阶段 B1-1：通知单测的日志使总量超 128KB（138KB），再扩到 256KB
  size_t n = 0;
  FILE* f = fopen("/tmp/td_runtime_test.log", "r");
  if (f != NULL) {
    n = fread(logbuf, 1, sizeof(logbuf) - 1, f);
    fclose(f);
  }
  logbuf[n] = '\0';
  CHECK(strstr(logbuf, "jni vm captured") != NULL);
  CHECK(strstr(logbuf,
               "jni cache slot 0 android/app/Activity.requestPermissions "
               "ok") != NULL);
  CHECK(strstr(logbuf,
               "jni cache slot 7 android/content/IntentFilter.<init> "
               "ok") != NULL);
  CHECK(strstr(logbuf,
               "jni cache slot 8 android/view/MotionEvent.getAction "
               "ok") != NULL);
  CHECK(strstr(logbuf,
               "jni cache slot 9 android/app/Activity."
               "startActivityForResult ok") != NULL);
  // D-75 H1：Looper 槽位填充行与 Handler 建成功行（失败注入的
  // "ui handler unavailable" 行也在同一日志里，不另断言）。
  CHECK(strstr(logbuf,
               "jni cache slot 12 android/os/Looper.getMainLooper "
               "ok") != NULL);
  CHECK(strstr(logbuf, "ui handler created") != NULL);
  // D-75 H3：tick 站点日志行（§4 排空 1 个、§5 排空 2 个；精确计数
  // 见测试内 count_log_occurrences 断言，此处只作存在性兜底）。
  CHECK(strstr(logbuf, "task ui resume tick: drained 1") != NULL);
  CHECK(strstr(logbuf, "task ui resume tick: drained 2") != NULL);
  CHECK(strstr(logbuf,
               "registered native nativeJs_greet "
               "(JLjava/lang/String;)Ljava/lang/String;") != NULL);
  CHECK(strstr(logbuf, "activity handle set") != NULL);
  CHECK(strstr(logbuf, "event 1 dispatched") != NULL);
  CHECK(strstr(logbuf, "input pump: motion event action=0") != NULL);
  CHECK(strstr(logbuf,
               "input pump: motion event consumed by preDispatch") !=
        NULL);
  // D-INT-78: the creation first frame is back (the D-INT-75
  // experiment exonerated it) — the log line is present again,
  // drawn in the new RGBA_8888 format.
  CHECK(strstr(logbuf, "native window: first frame 4 x 4 format 1") !=
        NULL);
  // D-INT-77: window geometry + buffer format ARE logged on creation
  // (the fake window is 4x4 RGBA_8888 at the first created call).
  CHECK(strstr(logbuf, "native window: 4 x 4 format 1") != NULL);
  // D-INT-78: the RGB_565 8x4 window is reformatted to RGBA_8888
  // before the log line, so it reports format 1 too; a failed
  // geometry call logs a warning and leaves the format as-is.
  CHECK(strstr(logbuf, "native window: 8 x 4 format 1") != NULL);
  CHECK(strstr(logbuf,
               "native window: setBuffersGeometry RGBA_8888 failed "
               "-22") != NULL);
  CHECK(strstr(logbuf, "register receiver action=") != NULL);
  CHECK(strstr(logbuf, "broadcast receiver registered") != NULL);
  CHECK(strstr(logbuf,
               "broadcast receiver registered com.example.demo.PING via "
               "registerReceiver 3-arg (flags=2)") != NULL);
  CHECK(strstr(logbuf, "broadcast registerReceiver failed") != NULL);
  CHECK(strstr(logbuf, "jni exception in registerReceiver:") != NULL);
  // S4-SF：nativeOnDebugLog 把 DEX 诊断行原样打进 td_log；异常路
  // 先 Describe 再 Clear、不打行。
  CHECK(strstr(logbuf, "dbg fps=60 frame_max=16 ms") != NULL);
  CHECK(strstr(logbuf,
               "jni exception in GetStringUTFChars (debug log):") != NULL);
  CHECK(strstr(logbuf,
               "broadcast receiver unregistered com.example.demo.PING") !=
        NULL);
  CHECK(strstr(logbuf,
               "broadcast unregister skipped: receiver owned by another "
               "instance") != NULL);
  CHECK(strstr(logbuf,
               "request permission android.permission.CAMERA code=43") !=
        NULL);
  CHECK(strstr(logbuf,
               "permission request android.permission.CAMERA code=43") !=
        NULL);
  CHECK(strstr(logbuf, "jni thread attached") != NULL);
  CHECK(strstr(logbuf, "jni attach failed") != NULL);
  CHECK(strstr(logbuf, "jni GetEnv failed: -2") != NULL);
  CHECK(strstr(logbuf,
               "registered native nativeOnPermissionResult "
               "(JI[Ljava/lang/String;[I)V") != NULL);
  CHECK(strstr(logbuf,
               "registered native nativeOnActivityResult "
               "(JIILandroid/content/Intent;)V") != NULL);
  CHECK(strstr(logbuf,
               "registered native nativeOnBroadcast "
               "(JLjava/lang/String;Landroid/content/Intent;)V") != NULL);
  // 第 4 阶段 E3：桥表满打日志 "bridge table full"。
  CHECK(strstr(logbuf, "bridge table full") != NULL);
  CHECK(strstr(logbuf,
               "register natives failed: nativeOnPermissionResult") != NULL);
  CHECK(strstr(logbuf,
               "register natives: nativeOnPermissionResult not declared, "
               "skipped") != NULL);
  CHECK(strstr(logbuf, "register natives: no receiver class, skipped") !=
        NULL);
  printf("runtime: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail == 0 ? 0 : 1;
}
