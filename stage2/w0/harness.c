/* W0 开工门禁探针 .so（第 2 阶段，非产品代码）。
 *
 * 只做一件事：ANativeActivity_onCreate 里经 JNI 调最小 DEX 的
 * Lcom/tiedirect/probe/Probe;.hello()，比对返回值 "TieDirect"，
 * 结果写 logcat（标签 W0Dex）。无窗口、无绘制、无事件循环——
 * 与第 1 阶段问候程序同一退化形态：黑屏 + 日志即验收。
 *
 * D-INT-28（2026-12-02）：首版直接 FindClass 找应用类，真机 FAIL。
 * 根因：从原生入口进来的 JNI 调用没有应用类加载器的上下文，
 * FindClass 走 framework 类加载器（boot/platform），看不到应用
 * DEX 里的类——NativeActivity 下 FindClass 的经典坑。DEX 本身
 * 没问题（448 字节、038、自验 75/75、独立校验 97/97）。修法：
 * 经 activity->clazz 调 getApplicationInfo() 取 sourceDir（APK
 * 路径），用 dalvik.system.PathClassLoader 建加载器，再
 * loadClass("com.tiedirect.probe.Probe")。注意 activity->clazz
 * 的 getClassLoader() 对 framework 类返回 null，别走那条路；
 * parent 用 ClassLoader.getSystemClassLoader()。
 *
 * D-INT-29（2026-12-02）：第二次真机：PathClassLoader ok、loadClass ok，
 * 随后 `W0: FAIL GetStaticMethodID hello`。静态检查已穷尽（DEX 逐字节复核、
 * GetStaticMethodID 写法也对），缺运行时的异常原文。本轮只加诊断、不改逻辑：
 * Fail() 里先 ExceptionDescribe 再清异常，并把异常的 toString() 经 logcat
 * 打出来（保证 adb logcat -s W0Dex 能看到）；loadClass ok 后打出载入类名。
 *
 * 编译（NDK r27c，与 tiecc 的 APK .so 同一路）：
 *   aarch64-linux-android26-clang -shared -fPIC -O2 harness.c -o libw0dex.so -llog
 */
#include <android/log.h>
#include <android/native_activity.h>
#include <jni.h>
#include <string.h>

#define TAG "W0Dex"

/* 每步 JNI 调用后查异常：有异常即把原文打到 logcat、记 FAIL 行、清异常、返回。
 * ExceptionDescribe 往 stderr 写（应用进程里未必进 logcat），所以再把异常的
 * toString() 经 __android_log_print 打出来，保证 adb logcat -s W0Dex 能看到。
 * 取文本前须先清异常（待处理异常时除少数 JNI 函数外其余调用都不安全），
 * 异常对象本身是局部引用，清异常后仍可调它的方法。 */
static int Fail(JNIEnv* env, const char* msg) {
  __android_log_print(ANDROID_LOG_ERROR, TAG, "W0: FAIL %s", msg);
  if (env != NULL && (*env)->ExceptionCheck(env)) {
    (*env)->ExceptionDescribe(env);
    jthrowable ex = (*env)->ExceptionOccurred(env);
    (*env)->ExceptionClear(env);
    if (ex != NULL) {
      jclass throwable_class = (*env)->GetObjectClass(env, ex);
      jmethodID to_string = throwable_class == NULL
          ? NULL
          : (*env)->GetMethodID(env, throwable_class, "toString",
                                "()Ljava/lang/String;");
      jstring text = to_string == NULL
          ? NULL
          : (jstring)(*env)->CallObjectMethod(env, ex, to_string);
      const char* c = text == NULL
          ? NULL
          : (*env)->GetStringUTFChars(env, text, NULL);
      __android_log_print(ANDROID_LOG_ERROR, TAG, "W0: exception: %s",
                          c != NULL ? c : "(unknown)");
      if (c != NULL) (*env)->ReleaseStringUTFChars(env, text, c);
      if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
      (*env)->DeleteLocalRef(env, ex);
    }
  }
  return 0;
}

void ANativeActivity_onCreate(ANativeActivity* activity, void* savedState,
                              size_t savedStateSize) {
  (void)savedState;
  (void)savedStateSize;
  __android_log_print(ANDROID_LOG_INFO, TAG, "W0: onCreate");
  JavaVM* vm = activity->vm;
  if (vm == NULL) {
    __android_log_print(ANDROID_LOG_ERROR, TAG, "W0: FAIL activity->vm == NULL");
    return;
  }
  JNIEnv* env = NULL;
  if ((*vm)->AttachCurrentThread(vm, &env, NULL) != 0 || env == NULL) {
    __android_log_print(ANDROID_LOG_ERROR, TAG, "W0: FAIL AttachCurrentThread");
    return;
  }

  /* 1. activity->clazz（Java NativeActivity 对象）→ getApplicationInfo()
   *    → ApplicationInfo.sourceDir（APK 路径）。 */
  jclass activity_class = (*env)->GetObjectClass(env, activity->clazz);
  if (activity_class == NULL) return (void)Fail(env, "GetObjectClass activity");
  jmethodID get_app_info = (*env)->GetMethodID(
      env, activity_class, "getApplicationInfo",
      "()Landroid/content/pm/ApplicationInfo;");
  if (get_app_info == NULL) return (void)Fail(env, "GetMethodID getApplicationInfo");
  jobject app_info =
      (*env)->CallObjectMethod(env, activity->clazz, get_app_info);
  if ((*env)->ExceptionCheck(env) || app_info == NULL) {
    return (void)Fail(env, "getApplicationInfo");
  }
  jclass app_info_class = (*env)->GetObjectClass(env, app_info);
  if (app_info_class == NULL) return (void)Fail(env, "GetObjectClass appInfo");
  jfieldID source_dir_field = (*env)->GetFieldID(env, app_info_class,
                                                 "sourceDir", "Ljava/lang/String;");
  if (source_dir_field == NULL) return (void)Fail(env, "GetFieldID sourceDir");
  jstring source_dir =
      (jstring)(*env)->GetObjectField(env, app_info, source_dir_field);
  if ((*env)->ExceptionCheck(env) || source_dir == NULL) {
    return (void)Fail(env, "get sourceDir");
  }

  /* 2. new PathClassLoader(sourceDir, ClassLoader.getSystemClassLoader())。
   *    PathClassLoader 是 framework 类，FindClass 找得到。 */
  jclass pcl_class = (*env)->FindClass(env, "dalvik/system/PathClassLoader");
  if (pcl_class == NULL) return (void)Fail(env, "FindClass PathClassLoader");
  jmethodID pcl_ctor = (*env)->GetMethodID(
      env, pcl_class, "<init>", "(Ljava/lang/String;Ljava/lang/ClassLoader;)V");
  if (pcl_ctor == NULL) return (void)Fail(env, "GetMethodID PathClassLoader.<init>");
  jclass loader_class = (*env)->FindClass(env, "java/lang/ClassLoader");
  if (loader_class == NULL) return (void)Fail(env, "FindClass ClassLoader");
  jmethodID get_sys_loader = (*env)->GetStaticMethodID(
      env, loader_class, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
  if (get_sys_loader == NULL) {
    return (void)Fail(env, "GetStaticMethodID getSystemClassLoader");
  }
  jobject sys_loader =
      (*env)->CallStaticObjectMethod(env, loader_class, get_sys_loader);
  if ((*env)->ExceptionCheck(env) || sys_loader == NULL) {
    return (void)Fail(env, "getSystemClassLoader");
  }
  jobject loader =
      (*env)->NewObject(env, pcl_class, pcl_ctor, source_dir, sys_loader);
  if ((*env)->ExceptionCheck(env) || loader == NULL) {
    return (void)Fail(env, "new PathClassLoader");
  }
  __android_log_print(ANDROID_LOG_INFO, TAG, "W0: PathClassLoader ok");

  /* 3. loader.loadClass("com.tiedirect.probe.Probe")。 */
  jmethodID load_class = (*env)->GetMethodID(
      env, pcl_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
  if (load_class == NULL) return (void)Fail(env, "GetMethodID loadClass");
  jstring probe_name = (*env)->NewStringUTF(env, "com.tiedirect.probe.Probe");
  if (probe_name == NULL) return (void)Fail(env, "NewStringUTF probe name");
  jclass probe = (jclass)(*env)->CallObjectMethod(env, loader, load_class,
                                                  probe_name);
  if ((*env)->ExceptionCheck(env) || probe == NULL) {
    return (void)Fail(env, "loadClass com.tiedirect.probe.Probe");
  }
  __android_log_print(ANDROID_LOG_INFO, TAG, "W0: loadClass ok");

  /* D-INT-29 诊断：打出实际载入的类名，确认与 DEX 里的类一致。
   * 诊断失败也不阻塞，只记一行。 */
  {
    jclass probe_class = (*env)->GetObjectClass(env, probe);
    jmethodID get_name = probe_class == NULL
        ? NULL
        : (*env)->GetMethodID(env, probe_class, "getName",
                              "()Ljava/lang/String;");
    jstring class_name = get_name == NULL
        ? NULL
        : (jstring)(*env)->CallObjectMethod(env, probe, get_name);
    const char* cn = class_name == NULL
        ? NULL
        : (*env)->GetStringUTFChars(env, class_name, NULL);
    __android_log_print(ANDROID_LOG_INFO, TAG, "W0: loaded class = %s",
                        cn != NULL ? cn : "(unknown)");
    if (cn != NULL) (*env)->ReleaseStringUTFChars(env, class_name, cn);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
  }

  /* 4. 以下与首版相同：调 hello()、比对 "TieDirect"。 */
  jmethodID hello =
      (*env)->GetStaticMethodID(env, probe, "hello", "()Ljava/lang/String;");
  if (hello == NULL) return (void)Fail(env, "GetStaticMethodID hello");
  __android_log_print(ANDROID_LOG_INFO, TAG, "W0: GetStaticMethodID ok");
  jstring result =
      (jstring)(*env)->CallStaticObjectMethod(env, probe, hello);
  if ((*env)->ExceptionCheck(env) || result == NULL) {
    return (void)Fail(env, "CallStaticObjectMethod returned null");
  }
  const char* s = (*env)->GetStringUTFChars(env, result, NULL);
  if (s != NULL && strcmp(s, "TieDirect") == 0) {
    __android_log_print(ANDROID_LOG_INFO, TAG, "W0: PASS hello() = TieDirect");
  } else {
    __android_log_print(ANDROID_LOG_ERROR, TAG, "W0: FAIL hello() = %s",
                        s != NULL ? s : "(null)");
  }
  if (s != NULL) (*env)->ReleaseStringUTFChars(env, result, s);
}
