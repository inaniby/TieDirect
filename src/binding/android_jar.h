// Platform android.jar discovery + signature verification (stage 2, W9).
//
// Design: stage2/STAGE2-DESIGN.md §1.2.7 (S2-N32), §3.3, §4 item 7, §8.2.
// Two routes converge in one BindingTable: user AAR dependencies from
// `@外部依赖库` (dependency.h) and the platform android.jar. The platform
// jar is read-only and never packaged (its classes never enter the DEX;
// they only appear as type/method references).
//
// Diagnostic codes (new in this module; see stage2/w9-NOTES.md for why
// the design doc's BND-131 cannot be used here):
//   BND-133  platform android.jar not found (discovery order exhausted,
//            or an authoritative --android-jar / TIECC_ANDROID_JAR path
//            does not exist). Hard failure; never fall back to a
//            hand-written signature table (design §1.2.7).
//   BND-134  a required platform method signature is missing from the
//            loaded android.jar (one error per missing row).
//
// NOTE on BND-131: stage 2 design appendix A.3 assigns BND-131 to
// "platform android.jar not found", but BND-131 is already defined by
// stage 1 (appendix A.3: duplicate class with different bytes) and
// implemented in binding_table.cpp. Per design §0.5 (S2-S6: diagnostic
// codes are only added, never changed or reused), this module uses the
// free codes BND-133/BND-134 instead. The design doc needs a one-line
// correction at W13.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "binding/dependency.h"
#include "common/diagnostics.h"

namespace tiedirect {

// One required platform API signature (design §3.3, 9 rows). The first
// eight rows live in android.jar; the ninth is the generated carrier
// class TieDirectReceiver, which is NOT in android.jar (its <init> is
// checked by the dex carrier-template tests, W1/W2), so verification
// against the platform table skips it (in_platform_jar == false).
struct PlatformSignature {
  const char* class_name;   // e.g. "android/app/Activity"
  const char* method_name;  // e.g. "requestPermissions"
  const char* descriptor;   // e.g. "([Ljava/lang/String;I)V"
  bool in_platform_jar;
};

// The full 9-row table (design §3.3). Points at static storage.
const PlatformSignature* platform_signatures(size_t* count_out);

// Discovery options (design §1.2.7). `explicit_path` is the
// --android-jar flag value ("" = flag not given; the flag itself is CLI
// work, not this module's — see the integration note in w9-NOTES.md).
// `fallback_path` overrides the built-in last resort
// "$HOME/workspace/aster-tiecode-plugin/tools/android.jar" ("" = use the
// built-in default); tests set it to a scratch path.
struct AndroidJarOptions {
  std::string explicit_path;
  uint16_t min_sdk = 26;  // $ANDROID_HOME/platforms/android-<minSdk>/android.jar
  std::string fallback_path;
};

// Discovery order (design §1.2.7):
//   --android-jar > TIECC_ANDROID_JAR > $ANDROID_HOME/platforms/
//   android-<minSdk>/android.jar > <fallback_path>.
// The first two are authoritative: when set but the file does not exist,
// discovery fails with BND-133 immediately instead of silently falling
// through to a possibly different-API-level jar (fail-closed, S2-S5).
// The last two are ambient candidates: a missing file just moves on.
// Returns "" + BND-133 on failure; the message names every candidate
// that was tried.
std::string FindAndroidJar(const AndroidJarOptions& opts, Diagnostics& diags);

// Per-row outcome of VerifyPlatformSignatures.
struct PlatformSignatureCheck {
  size_t matched = 0;                // rows found with exact descriptor
  size_t checked = 0;                // platform rows checked (8)
  std::vector<std::string> missing;  // "class.method(descriptor)" rows
};

// Verify the 8 platform rows against a loaded table (exact (class,
// method, descriptor) hit via BindingTable::find_method). Reports one
// BND-134 error per missing row and returns false on any miss; a fully
// matching table returns true with no diagnostics.
bool VerifyPlatformSignatures(const BindingTable& table, Diagnostics& diags,
                              PlatformSignatureCheck* result = nullptr);

// DEP-1 convergence entry point (design §4 item 7 / S2-N32): user
// dependencies (already-parsed @外部依赖库 declarations; empty for the
// greeting program) and the platform android.jar are loaded into ONE
// BindingTable in a single load_from_dependencies call, so the duplicate
// rule (BND-131) also applies across the two routes. Platform classes
// are recorded packaged=false (compile-only: read, never packaged).
// Hard-fails BND-133 when the platform jar cannot be found and BND-134
// when a required platform signature is missing; never falls back to a
// hand-written table. On any error the returned table must be treated as
// unusable (same convention as BindingTable::load).
BindingTable LoadBindingsWithPlatform(
    const std::vector<DependencyDecl>& deps,
    const AndroidJarOptions& jar_opts, const BindingOptions& opts,
    Diagnostics& diags);

}  // namespace tiedirect
