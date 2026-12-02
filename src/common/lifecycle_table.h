// lifecycle_table.h -- Android Activity lifecycle method table (stage-3 W3).
//
// The 13 lifecycle methods of design §3.7, with the parent signatures
// verified by the W0 probe against android.jar API 35
// (stage3/W0-PROBE-REPORT.md §4, `javap android.app.Activity`):
// every method exists in the Activity table; the four methods with a
// 2-param overload (onCreate, onSaveInstanceState, onRestoreInstanceState
// with PersistableBundle; onNewIntent with ComponentCaller) match on the
// 1-param form only -- a 2-param declaration is a signature mismatch.
//
// Shared by sema (override signature check, TD-F-511), HIR (lifecycle
// override function signatures) and the DEX backend (override method
// descriptors / access flags). Single source of truth: do not duplicate
// the table in those layers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace tiedirect {

// Parent visibility, in Java narrowing order (a wider declaration is a
// legal override; a narrower one is not).
enum class LifecycleAccess : uint8_t {
  kProtected = 0,
  kPublic = 1,
};

struct LifecycleMethodInfo {
  const char* name;
  LifecycleAccess access;   // parent (Activity) visibility
  const char* descriptor;   // JVM method descriptor, 1-param / 0-param form
};

// The 13 methods, in design §3.7 order.
inline constexpr LifecycleMethodInfo kLifecycleMethods[] = {
    {"onCreate", LifecycleAccess::kProtected, "(Landroid/os/Bundle;)V"},
    {"onStart", LifecycleAccess::kProtected, "()V"},
    {"onResume", LifecycleAccess::kProtected, "()V"},
    {"onPause", LifecycleAccess::kProtected, "()V"},
    {"onStop", LifecycleAccess::kProtected, "()V"},
    {"onDestroy", LifecycleAccess::kProtected, "()V"},
    {"onRestart", LifecycleAccess::kProtected, "()V"},
    {"onSaveInstanceState", LifecycleAccess::kProtected,
     "(Landroid/os/Bundle;)V"},
    {"onRestoreInstanceState", LifecycleAccess::kProtected,
     "(Landroid/os/Bundle;)V"},
    {"onNewIntent", LifecycleAccess::kProtected,
     "(Landroid/content/Intent;)V"},
    {"onConfigurationChanged", LifecycleAccess::kPublic,
     "(Landroid/content/res/Configuration;)V"},
    {"onLowMemory", LifecycleAccess::kPublic, "()V"},
    {"onBackPressed", LifecycleAccess::kPublic, "()V"},
};

inline constexpr size_t kLifecycleMethodCount =
    sizeof(kLifecycleMethods) / sizeof(kLifecycleMethods[0]);

// Lookup by name; nullptr when the name is not a lifecycle method.
// (The parser only accepts the 13 names, so a miss means "not reached
// through the parser" -- direct AST construction in tests.)
inline const LifecycleMethodInfo* find_lifecycle_method(
    const std::string& name) {
  for (size_t i = 0; i < kLifecycleMethodCount; ++i)
    if (name == kLifecycleMethods[i].name) return &kLifecycleMethods[i];
  return nullptr;
}

// DEX access flags for the parent visibility.
inline constexpr uint32_t kLifecycleAccessProtected = 0x4;  // ACC_PROTECTED
inline constexpr uint32_t kLifecycleAccessPublic = 0x1;     // ACC_PUBLIC

inline uint32_t lifecycle_access_flags(LifecycleAccess access) {
  return access == LifecycleAccess::kPublic ? kLifecycleAccessPublic
                                            : kLifecycleAccessProtected;
}

}  // namespace tiedirect
