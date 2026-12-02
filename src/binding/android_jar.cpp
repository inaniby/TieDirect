// Platform android.jar discovery + signature verification (stage 2, W9).
#include "binding/android_jar.h"

#include <cstdlib>
#include <filesystem>

#include "binding/diag_util.h"

namespace fs = std::filesystem;

namespace tiedirect {

namespace {

// Design §3.3: 6 classes, 9 rows. Row 9 is the generated carrier class
// (not in android.jar); it is listed so callers have the whole table in
// one place, with in_platform_jar == false marking the split.
const PlatformSignature kPlatformSignatures[] = {
    {"android/app/Activity", "requestPermissions",
     "([Ljava/lang/String;I)V", true},
    {"android/content/Context", "checkSelfPermission",
     "(Ljava/lang/String;)I", true},
    {"android/app/Activity", "shouldShowRequestPermissionRationale",
     "(Ljava/lang/String;)Z", true},
    {"android/content/Context", "registerReceiver",
     "(Landroid/content/BroadcastReceiver;Landroid/content/IntentFilter;)"
     "Landroid/content/Intent;",
     true},
    {"android/content/Intent", "getAction", "()Ljava/lang/String;", true},
    {"android/content/Intent", "getData", "()Landroid/net/Uri;", true},
    {"android/net/Uri", "toString", "()Ljava/lang/String;", true},
    {"android/content/IntentFilter", "<init>", "(Ljava/lang/String;)V",
     true},
    // Carrier class (generated into classes.dex by W1/W2); the package
    // prefix is the application's package, so no fixed binary name can
    // be listed here. Verified by the dex carrier-template tests.
    {"<app>/TieDirectReceiver", "<init>", "()V", false},
};

bool FileExists(const std::string& path) {
  if (path.empty()) return false;
  std::error_code ec;
  return fs::is_regular_file(fs::path(path), ec);
}

std::string EnvOrEmpty(const char* name) {
  const char* v = std::getenv(name);
  return v == nullptr ? "" : v;
}

std::string DefaultFallbackPath() {
  std::string home = EnvOrEmpty("HOME");
  if (home.empty()) return "";
  return home + "/workspace/aster-tiecode-plugin/tools/android.jar";
}

}  // namespace

const PlatformSignature* platform_signatures(size_t* count_out) {
  if (count_out != nullptr)
    *count_out = sizeof(kPlatformSignatures) / sizeof(kPlatformSignatures[0]);
  return kPlatformSignatures;
}

std::string FindAndroidJar(const AndroidJarOptions& opts,
                           Diagnostics& diags) {
  std::vector<std::string> tried;
  auto note = [&](const std::string& p) {
    if (!p.empty()) tried.push_back(p);
  };

  // 1. --android-jar (authoritative).
  if (!opts.explicit_path.empty()) {
    note(opts.explicit_path);
    if (FileExists(opts.explicit_path)) return opts.explicit_path;
    std::string tried_list;
    for (size_t i = 0; i < tried.size(); ++i) {
      if (i) tried_list += "、";
      tried_list += tried[i];
    }
    binding_detail::ReportError(
        diags, "BND-133",
        "--android-jar 指定的平台 android.jar 不存在: " +
            opts.explicit_path,
        opts.explicit_path);
    return "";
  }

  // 2. TIECC_ANDROID_JAR (authoritative).
  std::string env_jar = EnvOrEmpty("TIECC_ANDROID_JAR");
  if (!env_jar.empty()) {
    note(env_jar);
    if (FileExists(env_jar)) return env_jar;
    binding_detail::ReportError(
        diags, "BND-133",
        "环境变量 TIECC_ANDROID_JAR 指定的平台 android.jar 不存在: " +
            env_jar,
        env_jar);
    return "";
  }

  // 3. $ANDROID_HOME/platforms/android-<minSdk>/android.jar (ambient).
  std::string android_home = EnvOrEmpty("ANDROID_HOME");
  if (!android_home.empty()) {
    std::string cand = android_home + "/platforms/android-" +
                       std::to_string(opts.min_sdk) + "/android.jar";
    note(cand);
    if (FileExists(cand)) return cand;
  }

  // 4. Built-in fallback (ambient).
  std::string fallback =
      opts.fallback_path.empty() ? DefaultFallbackPath() : opts.fallback_path;
  if (!fallback.empty()) {
    note(fallback);
    if (FileExists(fallback)) return fallback;
  }

  std::string tried_list;
  for (size_t i = 0; i < tried.size(); ++i) {
    if (i) tried_list += "、";
    tried_list += tried[i];
  }
  binding_detail::ReportError(
      diags, "BND-133",
      "找不到平台 android.jar（已试: " +
          (tried_list.empty() ? "无候选路径" : tried_list) +
          "；可用 --android-jar 或 TIECC_ANDROID_JAR 指定）",
      "");
  return "";
}

bool VerifyPlatformSignatures(const BindingTable& table, Diagnostics& diags,
                              PlatformSignatureCheck* result) {
  PlatformSignatureCheck local;
  PlatformSignatureCheck& r = result != nullptr ? *result : local;
  r.matched = 0;
  r.checked = 0;
  r.missing.clear();
  size_t count = 0;
  const PlatformSignature* rows = platform_signatures(&count);
  for (size_t i = 0; i < count; ++i) {
    if (!rows[i].in_platform_jar) continue;  // carrier row: not in the jar
    ++r.checked;
    const MethodInfo* m = table.find_method(rows[i].class_name,
                                            rows[i].method_name,
                                            rows[i].descriptor);
    if (m != nullptr) {
      ++r.matched;
    } else {
      std::string row = std::string(rows[i].class_name) + "." +
                        rows[i].method_name + rows[i].descriptor;
      r.missing.push_back(row);
      binding_detail::ReportError(
          diags, "BND-134",
          "平台 android.jar 缺少必需的方法签名: " + row, "");
    }
  }
  return r.missing.empty();
}

BindingTable LoadBindingsWithPlatform(
    const std::vector<DependencyDecl>& deps,
    const AndroidJarOptions& jar_opts, const BindingOptions& opts,
    Diagnostics& diags) {
  std::string jar_path = FindAndroidJar(jar_opts, diags);
  if (jar_path.empty()) return BindingTable();  // BND-133 already reported

  std::vector<std::string> paths;
  std::vector<bool> packaged;
  std::vector<std::vector<std::string>> exclusions;
  if (!deps.empty()) {
    if (!ExpandDependencies(deps, &paths, &packaged, &exclusions, diags))
      return BindingTable();  // BND-14x already reported
  }
  // Platform jar last, compile-only (packaged=false: read, never packaged;
  // its classes never enter the DEX). Single load call so the duplicate
  // rule (BND-131) applies across user deps and the platform jar.
  paths.push_back(jar_path);
  packaged.push_back(false);
  exclusions.emplace_back();
  BindingTable table =
      BindingTable::load_from_dependencies(paths, packaged, exclusions, opts,
                                           diags);
  if (diags.has_errors()) return table;
  VerifyPlatformSignatures(table, diags);
  return table;
}

}  // namespace tiedirect
