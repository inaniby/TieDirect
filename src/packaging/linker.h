// .o -> .so/.exe linking.
//
// L-7: the APK .so path goes through the self-linker
// (src/packaging/self_linker.cpp + so_writer.cpp + gc.cpp): no
// subprocess, no NDK. Console executables still use the aarch64
// cross gcc driver (S4-L-N1), and an explicitly given runtime .c
// (TIEDIRECT_RUNTIME_C escape hatch) still goes through the NDK
// clang driver, because the self-linker cannot compile C (D-INT-24:
// host gcc emits libc.so.6 + GLIBC_* symbols the device cannot
// load). Inputs are backend .o bytes; on the self-link path they are
// linked in memory, never written to temp files. Root symbol:
// ANativeActivity_onCreate (shared library) or main (executable).
//
// LinkOptions is the frozen declaration the driver (src/cli/driver.h)
// carries an ODR-identical copy of under TIECC_HAVE_PIPELINE; at
// integration driver.h's copy is deleted in favour of this header.
// The fields below must stay byte-identical to driver.h's copy.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "common/diagnostics.h"
#include "packaging/self_linker.h"

namespace tiedirect {

struct LinkOptions {
  bool shared_library = true;
  bool strip = false;
  bool gc_sections = false;
  std::vector<std::string> gc_keep;
  std::string abi = "arm64-v8a";
  // D-INT-80: the link GC root symbol for a shared library (the
  // entry point kept alive with -u, and verified present after the
  // link). Default is the NativeActivity entry. The driver sets it
  // to the Activity-carrier JNI entry
  // (Java_<pkg>_TieDirectActivity_nativeOnActivityCreate) in
  // Activity mode: hardcoding ANativeActivity_onCreate there would
  // force an undefined symbol that does not exist in the object and
  // trip V-S10 (PKG-454). Empty means the default.
  std::string entry_symbol = "ANativeActivity_onCreate";
  // D-INT-24：APK .so 链接用的 minSdk。L-7 之前它决定 NDK clang
  // wrapper 的 API 级别（aarch64-linux-android<min_sdk>-clang）；
  // L-7 之后自写链接器不挑 wrapper，一份预编 td_runtime.o 覆盖
  // API 21–35（L-0 ⑦），本字段只保留在冻结的 LinkOptions 里、
  // 链接时不再使用。控制台可执行文件不走 NDK，此值只在
  // shared_library 时生效。
  int min_sdk = 26;
};

// Driver seam (LNK-1 option (a)): runtime discovery — env
// TIEDIRECT_RUNTIME_C, then src/runtime/td_runtime.c relative to the
// current working directory, then (if no undefined td_* symbol needs
// it) link without a runtime; when a td_* undefined symbol exists and
// no runtime file is found, PKG-433.
//
// L-5: on the APK path (.so), TIEDIRECT_RUNTIME_C still compiles the
// .c (seam tests + escape hatch); otherwise the prebuilt
// td_runtime.o is used (FindPrebuiltRuntime below) and the .c is
// never compiled. The console path (host gcc) still compiles the .c:
// the prebuilt .o is Android/bionic-only.
//
// L-7: the APK default path (prebuilt .o, no TIEDIRECT_RUNTIME_C)
// goes through the self-linker (link_objects routes it there):
// zero subprocess, zero NDK. TIEDIRECT_RUNTIME_C still takes the
// old NDK subprocess driver — the self-linker cannot compile C.
std::vector<uint8_t> linkObjectsToSharedLibrary(
    const std::vector<std::vector<uint8_t>>& objects,
    const LinkOptions& opts, Diagnostics& diags);

// L-5 (S4-L-4 (b)): expected SHA-256 of the shipped prebuilt
// td_runtime.o (src/runtime/td_runtime.o). Must match
// src/runtime/PREBUILT.md; update both when the runtime is rebuilt.
// The shipped .o is version-bound to tiecc: a hash mismatch is
// PKG-433 (stale or tampered object), never a silent fallback.
extern const char kPrebuiltRuntimeSha256[];

// L-5: find the prebuilt td_runtime.o. Order: TIEDIRECT_RUNTIME_O
// (explicit .o path) -> TIEDIRECT_RUNTIME_DIR (explicit dir) ->
// <exe dir>/td_runtime.o -> <exe dir>/src/runtime/td_runtime.o ->
// src/runtime/td_runtime.o (CWD). Returns "" when not found (no
// diagnostics). When found, the SHA-256 is verified against
// kPrebuiltRuntimeSha256; a mismatch sets PKG-433 and returns "".
std::string FindPrebuiltRuntime(Diagnostics& diags);

// L-7 (S4-L-4 (b)): expected SHA-256 of the shipped compiler-rt
// archive (src/runtime/libtd_rt_builtins.a). Must match
// src/runtime/PREBUILT.md; update both when the archive is rebuilt.
// Same version binding as the prebuilt .o: a hash mismatch is
// PKG-433 (stale or tampered file), never a silent fallback.
extern const char kPrebuiltBuiltinsSha256[];

// L-7: find the shipped compiler-rt archive. Order mirrors
// FindPrebuiltRuntime: TIEDIRECT_RT_BUILTINS_A (explicit .a path)
// -> TIEDIRECT_RUNTIME_DIR (explicit dir) -> <exe dir>/
// libtd_rt_builtins.a -> <exe dir>/src/runtime/
// libtd_rt_builtins.a -> src/runtime/libtd_rt_builtins.a (CWD).
// Returns "" when not found (no diagnostics). When found, the
// SHA-256 is verified against kPrebuiltBuiltinsSha256; a mismatch
// sets PKG-433 and returns "".
std::string FindPrebuiltBuiltins(Diagnostics& diags);

// L-6 (S4-L-5 (a)): diagnostic code for the shipped system library
// symbol list: missing / unreadable / SHA-256 mismatch / malformed.
inline constexpr char kErrSystemSymbolList[] = "PKG-438";

// L-6 (S4-L-5 (a)): expected SHA-256 of the shipped system library
// symbol list (src/runtime/system_symbols.txt). Must match
// src/runtime/PREBUILT.md; update both when the list is regenerated.
// The list is version-bound to tiecc, same management as the prebuilt
// .o: a hash mismatch is PKG-438 (stale or tampered file), never a
// silent fallback.
extern const char kSystemSymbolsSha256[];

// L-6: parse the shipped list's bytes ("<lib>\t<symbol>" per line,
// "#" comments, sorted). Fills both views of `out`. Malformed input
// (unknown library, bad line, duplicate pair, empty symbol, empty
// file) returns false with `error` set to the detail (no code prefix;
// the caller reports it as PKG-438).
bool ParseSystemSymbolList(const std::vector<uint8_t>& bytes,
                           self_linker::SystemSymbolList* out,
                           std::string* error);

// L-6: load the shipped list shared by the self-linker (§5.2 step 3)
// and verify-apk V-S10. Lookup order mirrors FindPrebuiltRuntime:
// TIEDIRECT_SYSTEM_SYMBOLS (explicit file) -> TIEDIRECT_RUNTIME_DIR
// (dir, same as the prebuilt .o) -> <exe dir>/system_symbols.txt ->
// <exe dir>/src/runtime/system_symbols.txt -> src/runtime/system_symbols.txt
// (CWD). The file's SHA-256 must equal kSystemSymbolsSha256. Any
// failure (missing / unreadable / hash mismatch / malformed) reports
// PKG-438 into `diags` and returns false.
bool LoadSystemSymbolList(self_linker::SystemSymbolList* out,
                          Diagnostics& diags);

struct LinkerConfig {
  std::string runtime_c_path;  // empty = no runtime object linked
  // L-5: explicit prebuilt .o path. When set, the .o is copied into
  // the temp dir as td_runtime.o and runtime_c_path is ignored (no
  // .c is compiled). Set by linkObjectsToSharedLibrary on the APK
  // path from FindPrebuiltRuntime.
  std::string runtime_o_path;
  std::string gcc_prefix = "aarch64-linux-gnu-";
  std::string temp_dir;        // empty = system temp dir
  // D-INT-24：NDK 形态的链接驱动。cc 为空时用 gcc_prefix + "gcc"；
  // strip_cmd 为空时用 gcc_prefix + "strip"。L-7 之后 NDK clang 只
  // 在显式给运行时 .c 的逃生口（TIEDIRECT_RUNTIME_C）上用；APK
  // 默认路径（预编 .o）走自写链接器，不用 cc / strip_cmd /
  // ndk_path。APK .so 必须走 NDK clang（bionic），宿主 gcc 链出的
  // 是 libc.so.6 + GLIBC_* 符号，真机 dlopen 失败闪退；ndk_path
  // 为空时自动发现。
  std::string ndk_path;
  std::string cc;
  std::string strip_cmd;
};

// D-INT-24：发现 Android NDK，顺序：ANDROID_NDK_HOME → TIECC_NDK →
// 本机默认候选 ~/workspace/aster-tiecode-plugin/tools/ndk。找不到
// 返回空串（调用方必须硬失败，禁止静默回落到宿主 gcc）。
std::string FindAndroidNdk();

// Primary API: explicit runtime .c path. Missing runtime_c_path is an
// error (PKG-433) — the caller declared the dependency. Set
// runtime_c_path empty only to link objects that need no runtime.
std::vector<uint8_t> link_objects(
    const std::vector<std::vector<uint8_t>>& objects,
    const LinkerConfig& config, const LinkOptions& opts,
    Diagnostics& diags);

// Minimal ELF64 inspection (AArch64 .o/.so): 0 = not an ELF file.
uint16_t elf_machine(const std::vector<uint8_t>& bytes);
bool elf_has_symbol(const std::vector<uint8_t>& bytes,
                    const std::string& name);
// Undefined (SHN_UNDEF) symbol names in an ELF object.
std::vector<std::string> elf_undefined_symbols(
    const std::vector<uint8_t>& bytes);
// D-INT-58 (V-S10)：强未定义符号（SHN_UNDEF 且绑定非弱）。弱未定义
// （STB_WEAK）在加载时解为 0，不拦 dlopen；强未定义必须能在本 .so
// 或其 DT_NEEDED 库里解析到，否则真机 dlopen 失败。
std::vector<std::string> elf_undefined_strong_symbols(
    const std::vector<uint8_t>& bytes);
// D-INT-58 (V-S10)：已定义符号名集合（SYMTAB / DYNSYM 中 shndx != 0
// 的条目），供未定义符号解析用。
std::unordered_set<std::string> elf_defined_symbols(
    const std::vector<uint8_t>& bytes);
// D-INT-24：.dynamic 段里的 DT_NEEDED 库名（按出现顺序，去重）。
// 无 .dynamic 段时返回空。
std::vector<std::string> elf_needed_libraries(
    const std::vector<uint8_t>& bytes);
// D-INT-24：.gnu.version_r（VERNEED）里登记的文件名与版本名
// （如 "libc.so.6"、"GLIBC_2.17"）。无 VERNEED 段时返回空。
// 供 verify-apk 拦宿主 glibc 产物：bionic 没有符号版本机制。
std::vector<std::string> elf_verneed_names(
    const std::vector<uint8_t>& bytes);

}  // namespace tiedirect
