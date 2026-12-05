// carrier_kind.h -- Activity 载体种类（D-INT-80，第 3 段 W12 之后）。
//
// 载体是 DEX 里的 TieDirectActivity 的父类 + 运行时入口的形态：
//   kNative   -- android/app/NativeActivity（默认；第 1–3 段的形态）。
//                .so 由 NativeActivity 经 android_dlopen_ext 加载，
//                JNI_OnLoad 从不调用，入口是 ANativeActivity_onCreate
//                包装器，输入走 AInputQueue，原生窗口由运行时接管。
//   kActivity -- android/app/Activity（D-INT-79 方案，D-INT-80 实施）。
//                .so 由生成的 onCreate 经 System.loadLibrary 加载
//                （JNI_OnLoad 会被调用），入口是新 JNI 方法
//                nativeOnActivityCreate，输入走 dispatchTouchEvent /
//                dispatchKeyEvent，无原生窗口。
//
// 种类由 CLI --carrier activity|native 选（默认 native），驱动层经
// BuildOptions.carrier 传给 DexBackend / AArch64Backend /
// ManifestDecl（三者各存一份，行为分支见各自模块）。NativeActivity
// 路径在 Activity 路径通过 W12 之前保留在树里（D-INT-79 §3.3）。
#pragma once

#include <cstdint>
#include <string>

namespace tiedirect {

enum class CarrierKind : uint8_t {
  kNative = 0,    // android/app/NativeActivity（默认）
  kActivity = 1,  // android/app/Activity
};

// 解析 --carrier 的值（"native" / "activity"）；非法返回 false。
// 空串视为默认（native），调用方不得把空串传进来——BuildOptions
// 的缺省 carrier 为空，驱动层先把它归一为 "native" 再调本函数。
inline bool carrier_kind_from_string(const std::string& s,
                                     CarrierKind* out) {
  if (s == "native") {
    *out = CarrierKind::kNative;
    return true;
  }
  if (s == "activity") {
    *out = CarrierKind::kActivity;
    return true;
  }
  return false;
}

inline const char* carrier_kind_name(CarrierKind kind) {
  return kind == CarrierKind::kActivity ? "activity" : "native";
}

}  // namespace tiedirect
