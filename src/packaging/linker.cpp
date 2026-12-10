// Linking .o -> .so/.exe. Two drivers share this file (L-7):
// the self-linker (LinkWithSelfLinker: L-2 resolve + L-4 GC + L-3
// write-out, in memory, no subprocess, no NDK) for the APK .so
// default path, and the subprocess driver (link_objects below) for
// console executables (S4-L-N1) and for an explicitly given runtime
// .c (TIEDIRECT_RUNTIME_C escape hatch: the self-linker cannot
// compile C).
#include "packaging/linker.h"

#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <cstring>
#include <filesystem>

#include "common/crypto.h"  // L-5: sha256_hex (prebuilt runtime check)
#include "packaging/diag_util.h"
#include "packaging/elf_reader.h"
#include "packaging/gc.h"         // L-7: GarbageCollectSections
#include "packaging/so_writer.h"  // L-7: WriteSharedObject

namespace tiedirect {
namespace {
using namespace packaging_detail;
// S4-L-1: the ELF readers live in elf_reader.h now (shared with the
// self-linker's input parser); the check helpers below use them.
using namespace elf_reader;
namespace fs = std::filesystem;

bool WriteFile(const fs::path& path, const std::vector<uint8_t>& data) {
  FILE* f = fopen(path.c_str(), "wb");
  if (f == nullptr) return false;
  size_t w = fwrite(data.data(), 1, data.size(), f);
  int close_rc = fclose(f);
  return w == data.size() && close_rc == 0;
}
bool WriteFileText(const fs::path& path, const std::string& text) {
  return WriteFile(path,
                   std::vector<uint8_t>(text.begin(), text.end()));
}
bool ReadFile(const fs::path& path, std::vector<uint8_t>* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (f == nullptr) return false;
  uint8_t buf[65536];
  size_t n;
  out->clear();
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
    out->insert(out->end(), buf, buf + n);
  bool ok = ferror(f) == 0;
  fclose(f);
  return ok;
}

// Run a command (argv, no shell) capturing stderr to a file and, when
// `stdout_path` is non-empty, stdout to a file (else /dev/null).
// Returns the exit status (0 = success) or -1 on spawn failure.
int RunCommand(const std::vector<std::string>& args,
               const fs::path& stderr_path,
               const fs::path& stdout_path = fs::path()) {
  std::vector<char*> argv;
  argv.reserve(args.size() + 1);
  for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
  argv.push_back(nullptr);
  pid_t pid = fork();
  if (pid < 0) return -1;
  if (pid == 0) {
    FILE* err = fopen(stderr_path.c_str(), "w");
    if (err != nullptr) {
      dup2(fileno(err), STDERR_FILENO);
    }
    // Silence stdout of the compiler driver (unless captured).
    FILE* out = stdout_path.empty()
                    ? fopen("/dev/null", "w")
                    : fopen(stdout_path.c_str(), "w");
    if (out != nullptr) dup2(fileno(out), STDOUT_FILENO);
    execvp(argv[0], argv.data());
    _exit(127);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) return -1;
  }
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return -1;
}

std::string ReadTextFile(const fs::path& path) {
  std::vector<uint8_t> bytes;
  if (!ReadFile(path, &bytes)) return {};
  return std::string(bytes.begin(), bytes.end());
}

// Does the toolchain provide liblog.so? `-print-file-name=`
// prints the bare name when the library is not found (e.g. a host
// toolchain without an Android sysroot/NDK). `cc` is the compiler
// driver binary (host gcc or NDK clang).
bool HasLibLog(const std::string& cc, const fs::path& dir) {
  fs::path out_path = dir / "liblog.query";
  fs::path err_path = dir / "liblog.err";
  std::vector<std::string> args = {cc, "-print-file-name=liblog.so"};
  if (RunCommand(args, err_path, out_path) != 0) return false;
  std::string text = ReadTextFile(out_path);
  size_t b = text.find_first_not_of(" \t\r\n");
  size_t e = text.find_last_not_of(" \t\r\n");
  if (b == std::string::npos) return false;
  text = text.substr(b, e - b + 1);
  if (text == "liblog.so") return false;
  return fs::exists(text);
}

// Stage 2 (D-INT-26): the runtime's input pump calls libandroid
// (ALooper_*, AInputQueue_*, ANativeActivity_finish). Same probe as
// HasLibLog; the .so link adds -landroid when the toolchain provides
// it, so a missing libandroid fails the link instead of the load.
bool HasLibAndroid(const std::string& cc, const fs::path& dir) {
  fs::path out_path = dir / "libandroid.query";
  fs::path err_path = dir / "libandroid.err";
  std::vector<std::string> args = {cc, "-print-file-name=libandroid.so"};
  if (RunCommand(args, err_path, out_path) != 0) return false;
  std::string text = ReadTextFile(out_path);
  size_t b = text.find_first_not_of(" \t\r\n");
  size_t e = text.find_last_not_of(" \t\r\n");
  if (b == std::string::npos) return false;
  text = text.substr(b, e - b + 1);
  if (text == "libandroid.so") return false;
  return fs::exists(text);
}

// D-INT-24：NDK 发现。NDK clang wrapper 自带正确的 sysroot、目标
// triple 与默认链接参数，是官方支持的 bionic 链接形态；宿主
// aarch64-linux-gnu-gcc 链出 libc.so.6 + GLIBC_* 符号，真机无法
// 加载（见 Aster 的 VERNEED 教训 A-16 与 rseq SIGSYS 教训）。
// L-7：只在显式给运行时 .c 的逃生口上用（APK 默认路径走自写
// 链接器，不再发现 NDK）。
bool IsValidNdk(const fs::path& dir) {
  return fs::is_directory(dir) &&
         fs::exists(dir / "toolchains/llvm/prebuilt/linux-x86_64/bin" /
                    "aarch64-linux-android26-clang");
}

// L-7: APK .so via the self-linker (L-2 resolve + L-4 GC + L-3
// write-out). No subprocess, no NDK, no temp files. `config`
// carries the prebuilt td_runtime.o path (empty when no runtime
// object is needed — config.runtime_c_path is "__none__" then);
// the compiler-rt archive comes from FindPrebuiltBuiltins.
std::vector<uint8_t> LinkWithSelfLinker(
    const std::vector<std::vector<uint8_t>>& objects,
    const LinkerConfig& config, const LinkOptions& opts,
    Diagnostics& diags) {
  self_linker::LinkInput in;
  in.objects = objects;
  if (!config.runtime_o_path.empty()) {
    std::vector<uint8_t> rt_bytes;
    if (!ReadFile(config.runtime_o_path, &rt_bytes)) {
      ReportError(diags, "PKG-431",
                  "预编运行时目标文件读取失败: " + config.runtime_o_path);
      return {};
    }
    in.objects.push_back(std::move(rt_bytes));
    // The runtime needs compiler-rt archive members (emutls, outline
    // atomics); without the archive its CALL26s stay undefined, so a
    // missing archive is a hard error here, not a silent omission.
    std::string builtins = FindPrebuiltBuiltins(diags);
    if (diags.has_errors()) return {};  // PKG-433
    if (builtins.empty()) {
      ReportError(diags, "PKG-433",
                  "预编 compiler-rt 归档缺失：未找到 libtd_rt_builtins.a "
                  "（或设置 TIEDIRECT_RT_BUILTINS_A / "
                  "TIEDIRECT_RUNTIME_DIR）");
      return {};
    }
    std::vector<uint8_t> archive_bytes;
    if (!ReadFile(builtins, &archive_bytes)) {
      ReportError(diags, "PKG-431",
                  "预编 compiler-rt 归档读取失败: " + builtins);
      return {};
    }
    in.archives.push_back(std::move(archive_bytes));
  } else {
    // No runtime object: the archive is optional (only the runtime
    // references its members); include it when it is findable.
    std::string builtins = FindPrebuiltBuiltins(diags);
    if (diags.has_errors()) return {};  // PKG-433 (tampered file)
    if (!builtins.empty()) {
      std::vector<uint8_t> archive_bytes;
      if (ReadFile(builtins, &archive_bytes))
        in.archives.push_back(std::move(archive_bytes));
    }
  }
  // System symbols: the shipped list, shared with verify-apk V-S10
  // (L-6). A problem here is PKG-438.
  self_linker::SystemSymbolList sys_list;
  if (!LoadSystemSymbolList(&sys_list, diags)) return {};
  in.sys_syms = sys_list.provider;

  self_linker::LinkResult resolved;
  if (!self_linker::LinkObjects(in, &resolved, &diags)) return {};

  // L-4 GC (S4-L-6 (a)). With gc_sections=false this still validates
  // the roots and returns a copy — the same post-check the old driver
  // ran (PKG-432) without dropping anything.
  self_linker::GcOptions gc_opts;
  gc_opts.entry_symbol =
      opts.entry_symbol.empty() ? "ANativeActivity_onCreate"
                                : opts.entry_symbol;
  gc_opts.gc_keep = opts.gc_keep;
  gc_opts.gc_sections = opts.gc_sections;
  self_linker::LinkResult kept;
  if (!self_linker::GarbageCollectSections(resolved, gc_opts, &kept,
                                          &diags))
    return {};

  self_linker::SoWriterOptions so_opts;
  so_opts.strip = opts.strip;
  self_linker::WrittenSo so;
  if (!self_linker::WriteSharedObject(kept, so_opts, &so, &diags))
    return {};

  // Post-checks, same as the old driver below: the root symbol must
  // be present (PKG-432) and the product must be an AArch64 ELF
  // (PKG-431).
  if (!self_linker::CheckRootSymbolPresent(so.bytes, gc_opts.entry_symbol,
                                          &diags))
    return {};
  if (elf_machine(so.bytes) != 183) {
    ReportError(diags, "PKG-431", "链接产物不是 AArch64 ELF");
    return {};
  }
  return so.bytes;
}


}  // namespace

std::string FindAndroidNdk() {
  const char* env = std::getenv("ANDROID_NDK_HOME");
  if (env != nullptr && env[0] != '\0' && IsValidNdk(env))
    return env;
  env = std::getenv("TIECC_NDK");
  if (env != nullptr && env[0] != '\0' && IsValidNdk(env)) return env;
  const char* home = std::getenv("HOME");
  if (home != nullptr && home[0] != '\0') {
    fs::path cand = fs::path(home) / "workspace/aster-tiecode-plugin" /
                    "tools/ndk";
    if (IsValidNdk(cand)) return cand.string();
  }
  return {};
}

uint16_t elf_machine(const std::vector<uint8_t>& bytes) {
  if (bytes.size() < 20) return 0;
  if (bytes[0] != 0x7F || bytes[1] != 'E' || bytes[2] != 'L' ||
      bytes[3] != 'F')
    return 0;
  return Rd16(bytes.data() + 18);
}

bool elf_has_symbol(const std::vector<uint8_t>& bytes,
                    const std::string& name) {
  ElfSections h = ParseElfHeader(bytes);
  if (!h.ok) return false;
  bool found = false;
  ForEachSection(bytes, h, [&](size_t, uint32_t type, uint32_t link,
                               uint64_t off, uint64_t size,
                               uint64_t entsize) {
    if (type != 2 && type != 11) return true;  // SYMTAB / DYNSYM
    if (entsize != 24 || link >= h.shnum) return true;
    // Linked string table.
    size_t str_off = 0;
    uint64_t str_size = 0;
    ForEachSection(bytes, h, [&](size_t i, uint32_t, uint32_t, uint64_t o,
                                 uint64_t s, uint64_t) {
      if (i == link) {
        str_off = static_cast<size_t>(o);
        str_size = s;
      }
      return true;
    });
    if (str_off == 0 && str_size == 0) return true;
    size_t count = size / 24;
    for (size_t i = 0; i < count; ++i) {
      size_t sym_off = static_cast<size_t>(off) + i * 24;
      if (sym_off + 24 > bytes.size()) break;
      uint32_t name_off = Rd32(bytes.data() + sym_off);
      if (name_off >= str_size) continue;
      const char* s =
          reinterpret_cast<const char*>(bytes.data() + str_off + name_off);
      size_t max_len = str_size - name_off;
      size_t len = 0;
      while (len < max_len && s[len] != '\0') ++len;
      if (std::string(s, len) == name) {
        found = true;
        return false;
      }
    }
    return true;
  });
  return found;
}

std::vector<std::string> elf_undefined_symbols(
    const std::vector<uint8_t>& bytes) {
  std::vector<std::string> out;
  ElfSections h = ParseElfHeader(bytes);
  if (!h.ok) return out;
  ForEachSection(bytes, h, [&](size_t, uint32_t type, uint32_t link,
                               uint64_t off, uint64_t size,
                               uint64_t entsize) {
    if (type != 2 && type != 11) return true;
    if (entsize != 24 || link >= h.shnum) return true;
    size_t str_off = 0;
    uint64_t str_size = 0;
    ForEachSection(bytes, h, [&](size_t i, uint32_t, uint32_t, uint64_t o,
                                 uint64_t s, uint64_t) {
      if (i == link) {
        str_off = static_cast<size_t>(o);
        str_size = s;
      }
      return true;
    });
    size_t count = size / 24;
    for (size_t i = 0; i < count; ++i) {
      size_t sym_off = static_cast<size_t>(off) + i * 24;
      if (sym_off + 24 > bytes.size()) break;
      uint16_t shndx = Rd16(bytes.data() + sym_off + 6);
      if (shndx != 0) continue;  // SHN_UNDEF only
      uint32_t name_off = Rd32(bytes.data() + sym_off);
      if (name_off == 0 || name_off >= str_size) continue;
      const char* s =
          reinterpret_cast<const char*>(bytes.data() + str_off + name_off);
      size_t max_len = str_size - name_off;
      size_t len = 0;
      while (len < max_len && s[len] != '\0') ++len;
      out.emplace_back(s, len);
    }
    return true;
  });
  return out;
}

// D-INT-58 (V-S10)：强未定义符号。Elf64_Sym：st_name(u32) st_info(u8)
// st_other(u8) st_shndx(u16) st_value(u64) st_size(u64)；绑定取
// st_info 高 4 位（0 LOCAL / 1 GLOBAL / 2 WEAK / 10 GNU_UNIQUE）。
// 只收 DYNSYM（共享库加载只看动态符号表；SYMTAB 已 strip 的 .so
// 无此节）。空名与 LOCAL 排除；WEAK 排除（加载时解为 0）。
std::vector<std::string> elf_undefined_strong_symbols(
    const std::vector<uint8_t>& bytes) {
  std::vector<std::string> out;
  ElfSections h = ParseElfHeader(bytes);
  if (!h.ok) return out;
  ForEachSection(bytes, h, [&](size_t, uint32_t type, uint32_t link,
                               uint64_t off, uint64_t size,
                               uint64_t entsize) {
    if (type != 11) return true;  // DYNSYM only
    if (entsize != 24 || link >= h.shnum) return true;
    size_t str_off = 0;
    uint64_t str_size = 0;
    ForEachSection(bytes, h, [&](size_t i, uint32_t, uint32_t, uint64_t o,
                                 uint64_t s, uint64_t) {
      if (i == link) {
        str_off = static_cast<size_t>(o);
        str_size = s;
      }
      return true;
    });
    size_t count = size / 24;
    for (size_t i = 0; i < count; ++i) {
      size_t sym_off = static_cast<size_t>(off) + i * 24;
      if (sym_off + 24 > bytes.size()) break;
      uint16_t shndx = Rd16(bytes.data() + sym_off + 6);
      if (shndx != 0) continue;  // SHN_UNDEF only
      uint8_t info = bytes[sym_off + 4];
      uint8_t bind = static_cast<uint8_t>(info >> 4);
      if (bind == 0 || bind == 2) continue;  // LOCAL / WEAK
      uint32_t name_off = Rd32(bytes.data() + sym_off);
      if (name_off == 0 || name_off >= str_size) continue;
      const char* s =
          reinterpret_cast<const char*>(bytes.data() + str_off + name_off);
      size_t max_len = str_size - name_off;
      size_t len = 0;
      while (len < max_len && s[len] != '\0') ++len;
      out.emplace_back(s, len);
    }
    return true;
  });
  return out;
}

// D-INT-58 (V-S10)：已定义符号名集合（SYMTAB / DYNSYM 中 shndx != 0）。
std::unordered_set<std::string> elf_defined_symbols(
    const std::vector<uint8_t>& bytes) {
  std::unordered_set<std::string> out;
  ElfSections h = ParseElfHeader(bytes);
  if (!h.ok) return out;
  ForEachSection(bytes, h, [&](size_t, uint32_t type, uint32_t link,
                               uint64_t off, uint64_t size,
                               uint64_t entsize) {
    if (type != 2 && type != 11) return true;  // SYMTAB / DYNSYM
    if (entsize != 24 || link >= h.shnum) return true;
    size_t str_off = 0;
    uint64_t str_size = 0;
    ForEachSection(bytes, h, [&](size_t i, uint32_t, uint32_t, uint64_t o,
                                 uint64_t s, uint64_t) {
      if (i == link) {
        str_off = static_cast<size_t>(o);
        str_size = s;
      }
      return true;
    });
    size_t count = size / 24;
    for (size_t i = 0; i < count; ++i) {
      size_t sym_off = static_cast<size_t>(off) + i * 24;
      if (sym_off + 24 > bytes.size()) break;
      uint16_t shndx = Rd16(bytes.data() + sym_off + 6);
      if (shndx == 0) continue;  // defined only
      uint32_t name_off = Rd32(bytes.data() + sym_off);
      if (name_off == 0 || name_off >= str_size) continue;
      const char* s =
          reinterpret_cast<const char*>(bytes.data() + str_off + name_off);
      size_t max_len = str_size - name_off;
      size_t len = 0;
      while (len < max_len && s[len] != '\0') ++len;
      out.emplace(s, len);
    }
    return true;
  });
  return out;
}

// D-INT-24：读某节链接的字符串表（sh_link）里偏移 name_off 处的
// NUL 结尾串。越界返回 false。
bool StrTabString(const std::vector<uint8_t>& bytes, size_t str_off,
                  uint64_t str_size, uint32_t name_off, std::string* out) {
  if (name_off >= str_size) return false;
  size_t start = str_off + name_off;
  if (start >= bytes.size()) return false;
  size_t max_len = static_cast<size_t>(str_size) - name_off;
  size_t len = 0;
  while (len < max_len && start + len < bytes.size() &&
         bytes[start + len] != '\0')
    ++len;
  *out = std::string(reinterpret_cast<const char*>(bytes.data() + start),
                     len);
  return true;
}

std::vector<std::string> elf_needed_libraries(
    const std::vector<uint8_t>& bytes) {
  std::vector<std::string> out;
  ElfSections h = ParseElfHeader(bytes);
  if (!h.ok) return out;
  ForEachSection(bytes, h, [&](size_t, uint32_t type, uint32_t link,
                               uint64_t off, uint64_t size,
                               uint64_t /*entsize*/) {
    if (type != 6) return true;  // SHT_DYNAMIC
    if (link >= h.shnum) return true;
    size_t str_off = 0;
    uint64_t str_size = 0;
    ForEachSection(bytes, h, [&](size_t i, uint32_t, uint32_t, uint64_t o,
                                 uint64_t s, uint64_t) {
      if (i == link) {
        str_off = static_cast<size_t>(o);
        str_size = s;
      }
      return true;
    });
    // Elf64_Dyn：d_tag(i64) + d_val(u64)，每项 16 字节。
    size_t count = size / 16;
    for (size_t i = 0; i < count; ++i) {
      size_t eoff = static_cast<size_t>(off) + i * 16;
      if (eoff + 16 > bytes.size()) break;
      int64_t tag = static_cast<int64_t>(Rd64(bytes.data() + eoff));
      if (tag == 0) break;  // DT_NULL
      if (tag != 1) continue;  // DT_NEEDED
      uint32_t name_off =
          static_cast<uint32_t>(Rd64(bytes.data() + eoff + 8));
      std::string name;
      if (!StrTabString(bytes, str_off, str_size, name_off, &name))
        continue;
      if (std::find(out.begin(), out.end(), name) == out.end())
        out.push_back(name);
    }
    return true;
  });
  return out;
}

std::vector<std::string> elf_verneed_names(
    const std::vector<uint8_t>& bytes) {
  std::vector<std::string> out;
  ElfSections h = ParseElfHeader(bytes);
  if (!h.ok) return out;
  ForEachSection(bytes, h, [&](size_t, uint32_t type, uint32_t link,
                               uint64_t off, uint64_t size,
                               uint64_t /*entsize*/) {
    if (type != 0x6ffffffe) return true;  // SHT_GNU_verneed
    if (link >= h.shnum) return true;
    size_t str_off = 0;
    uint64_t str_size = 0;
    ForEachSection(bytes, h, [&](size_t i, uint32_t, uint32_t, uint64_t o,
                                 uint64_t s, uint64_t) {
      if (i == link) {
        str_off = static_cast<size_t>(o);
        str_size = s;
      }
      return true;
    });
    // Elf64_Verneed 16 字节：vn_version(u16) vn_cnt(u16) vn_file(u32)
    // vn_aux(u32) vn_next(u32)；Elf64_Vernaux 16 字节：vna_hash(u32)
    // vna_flags(u16) vna_other(u16) vna_name(u32) vna_next(u32)。
    size_t pos = static_cast<size_t>(off);
    size_t end = static_cast<size_t>(off + size);
    while (pos + 16 <= end && pos + 16 <= bytes.size()) {
      uint32_t file_off = Rd32(bytes.data() + pos + 4);
      uint32_t aux_off = Rd32(bytes.data() + pos + 8);
      uint32_t next = Rd32(bytes.data() + pos + 12);
      std::string file;
      if (StrTabString(bytes, str_off, str_size, file_off, &file))
        out.push_back(file);
      if (aux_off != 0) {
        size_t apos = pos + aux_off;
        while (apos + 16 <= end && apos + 16 <= bytes.size()) {
          uint32_t name_off = Rd32(bytes.data() + apos + 8);
          uint32_t anext = Rd32(bytes.data() + apos + 12);
          std::string name;
          if (StrTabString(bytes, str_off, str_size, name_off, &name))
            out.push_back(name);
          if (anext == 0) break;
          apos += anext;
        }
      }
      if (next == 0) break;
      pos += next;
    }
    return true;
  });
  return out;
}

std::vector<uint8_t> link_objects(
    const std::vector<std::vector<uint8_t>>& objects,
    const LinkerConfig& config, const LinkOptions& opts,
    Diagnostics& diags) {
  if (objects.empty()) {
    ReportError(diags, "PKG-430", "链接输入为空（无目标文件）");
    return {};
  }
  // L-5: the runtime comes from either a prebuilt .o (runtime_o_path,
  // copied in as-is) or a .c (runtime_c_path, compiled). One of them
  // must be given.
  if (config.runtime_o_path.empty() && config.runtime_c_path.empty()) {
    ReportError(diags, "PKG-433",
                "运行时源文件缺失：未传入 src/runtime/td_runtime.c 路径");
    return {};
  }
  // L-7: the APK .so path goes through the self-linker (no
  // subprocess, no NDK). The subprocess driver below stays for
  // console executables (S4-L-N1) and for an explicitly given
  // runtime .c (the TIEDIRECT_RUNTIME_C escape hatch: the
  // self-linker cannot compile C). "__none__" means no runtime
  // object at all (no td_* symbol used); the self-linker simply
  // links without one.
  if (opts.shared_library &&
      (!config.runtime_o_path.empty() ||
       config.runtime_c_path == "__none__")) {
    return LinkWithSelfLinker(objects, config, opts, diags);
  }
  if (!config.runtime_o_path.empty()) {
    if (!fs::exists(config.runtime_o_path)) {
      ReportError(diags, "PKG-433",
                  "运行时目标文件不存在: " + config.runtime_o_path);
      return {};
    }
  } else if (!fs::exists(config.runtime_c_path)) {
    ReportError(diags, "PKG-433",
                "运行时源文件不存在: " + config.runtime_c_path);
    return {};
  }
  for (size_t i = 0; i < objects.size(); ++i) {
    if (elf_machine(objects[i]) != 183) {
      ReportError(diags, "PKG-431",
                  "链接输入 #" + std::to_string(i) +
                      " 不是 AArch64 ELF 目标文件");
      return {};
    }
  }
  fs::path base =
      config.temp_dir.empty()
          ? fs::temp_directory_path()
          : fs::path(config.temp_dir);
  std::string dir_template = (base / "tiedirect-link-XXXXXX").string();
  std::vector<char> tmpl(dir_template.begin(), dir_template.end());
  tmpl.push_back('\0');
  char* made = mkdtemp(tmpl.data());
  if (made == nullptr) {
    ReportError(diags, "PKG-431", "无法创建临时链接目录");
    return {};
  }
  fs::path dir = made;
  auto cleanup = [&]() {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
      fs::remove(entry.path(), ec);
    }
    fs::remove(dir, ec);
  };
  std::vector<fs::path> obj_paths;
  for (size_t i = 0; i < objects.size(); ++i) {
    fs::path p = dir / ("obj" + std::to_string(i) + ".o");
    if (!WriteFile(p, objects[i])) {
      ReportError(diags, "PKG-431", "临时目标文件写盘失败");
      cleanup();
      return {};
    }
    obj_paths.push_back(p);
  }
  fs::path runtime_obj = dir / "td_runtime.o";
  // D-INT-24：链接驱动。cc/strip_cmd 由调用方指定（APK .so 走 NDK
  // clang + llvm-strip），未指定时沿用 gcc_prefix 的宿主交叉 gcc
  //（控制台可执行文件与单元测试）。
  std::string cc = config.cc.empty() ? config.gcc_prefix + "gcc"
                                     : config.cc;
  std::string strip_cmd = config.strip_cmd.empty()
                              ? config.gcc_prefix + "strip"
                              : config.strip_cmd;
  // L-5: prebuilt .o — copy it in, do not compile. (The .c path
  // below is unchanged: console builds and the explicit
  // TIEDIRECT_RUNTIME_C escape hatch still compile the .c.)
  if (!config.runtime_o_path.empty()) {
    std::vector<uint8_t> rt_bytes;
    if (!ReadFile(config.runtime_o_path, &rt_bytes) ||
        !WriteFile(runtime_obj, rt_bytes)) {
      ReportError(diags, "PKG-431",
                  "预编运行时目标文件读取/写盘失败: " +
                      config.runtime_o_path);
      cleanup();
      return {};
    }
  } else {
    std::vector<std::string> args = {cc, "-c",
                                     "-fPIC", "-O2",
                                     config.runtime_c_path, "-o",
                                     runtime_obj.string()};
    fs::path err_path = dir / "cc.err";
    int rc = RunCommand(args, err_path);
    if (rc != 0) {
      std::string err = ReadTextFile(err_path);
      ReportError(diags, "PKG-431",
                  "运行时编译失败 (rc=" + std::to_string(rc) + "): " +
                      err.substr(0, 500));
      cleanup();
      return {};
    }
  }
  fs::path out_path = dir / (opts.shared_library ? "libapp.so" : "app");
  {
    std::vector<std::string> args = {cc};
    if (opts.shared_library) args.push_back("-shared");
    args.push_back("-fPIC");
    if (opts.gc_sections) args.push_back("-Wl,--gc-sections");
    // GC roots: GNU ld has no --gc-keep flag; -u forces the symbol
    // undefined, which keeps it (and its closure) as a root.
    // (NDK clang 用 lld，同样接受 -Wl,-u,<sym>。)
    // D-INT-80: the root is opts.entry_symbol (default
    // ANativeActivity_onCreate); the Activity carrier has no such
    // symbol, so hardcoding it would force a strong undefined.
    std::vector<std::string> roots = opts.gc_keep;
    roots.push_back(opts.shared_library
                        ? (opts.entry_symbol.empty()
                               ? "ANativeActivity_onCreate"
                               : opts.entry_symbol)
                        : "main");
    if (opts.gc_sections) {
      for (const auto& r : roots) {
        args.push_back("-Wl,-u," + r);
      }
    }
    for (const auto& p : obj_paths) args.push_back(p.string());
    args.push_back(runtime_obj.string());
    // -llog is linked only when the toolchain provides it
    // (Android sysroot/NDK); host toolchains without one link the
    // .so without it — see DEVIATIONS.md D-C10. NDK clang 下探针
    // 命中 sysroot stub，-llog 自动带上。
    if (HasLibLog(cc, dir)) args.push_back("-llog");
    // Stage 2 (D-INT-26): -landroid for the runtime input pump
    // (ALooper_*/AInputQueue_*/ANativeActivity_finish), same probe.
    if (opts.shared_library && HasLibAndroid(cc, dir)) {
      args.push_back("-landroid");
    }
    args.push_back("-o");
    args.push_back(out_path.string());
    fs::path err_path = dir / "ld.err";
    int rc = RunCommand(args, err_path);
    if (rc != 0) {
      std::string err = ReadTextFile(err_path);
      ReportError(diags, "PKG-431",
                  "链接失败 (rc=" + std::to_string(rc) + "): " +
                      err.substr(0, 500));
      cleanup();
      return {};
    }
  }
  if (opts.strip) {
    std::vector<std::string> args = {strip_cmd,
                                     "--strip-unneeded", out_path.string()};
    fs::path err_path = dir / "strip.err";
    int rc = RunCommand(args, err_path);
    if (rc != 0) {
      ReportError(diags, "PKG-431",
                  "strip 失败 (rc=" + std::to_string(rc) + ")");
      cleanup();
      return {};
    }
  }
  std::vector<uint8_t> result;
  if (!ReadFile(out_path, &result)) {
    ReportError(diags, "PKG-431", "链接产物读取失败");
    cleanup();
    return {};
  }
  cleanup();
  // D-INT-80: same root as the -u list above (opts.entry_symbol,
  // default ANativeActivity_onCreate).
  const std::string root =
      opts.shared_library
          ? (opts.entry_symbol.empty() ? "ANativeActivity_onCreate"
                                       : opts.entry_symbol)
          : "main";
  if (!elf_has_symbol(result, root)) {
    ReportError(diags, "PKG-432",
                "链接产物缺少根符号: " + root);
    return {};
  }
  if (elf_machine(result) != 183) {
    ReportError(diags, "PKG-431", "链接产物不是 AArch64 ELF");
    return {};
  }
  return result;
}

const char kPrebuiltRuntimeSha256[] =
    "24e5ef3b463de9fca54de29851e68f93be494e4b178403accdce58b0b2708553";

std::string FindPrebuiltRuntime(Diagnostics& diags) {
  std::string cand;
  const char* env_o = std::getenv("TIEDIRECT_RUNTIME_O");
  if (env_o != nullptr && env_o[0] != '\0') {
    cand = env_o;
  } else {
    const char* env_dir = std::getenv("TIEDIRECT_RUNTIME_DIR");
    if (env_dir != nullptr && env_dir[0] != '\0')
      cand = (fs::path(env_dir) / "td_runtime.o").string();
  }
  if (cand.empty()) {
    // Exe-adjacent (mirrors driver.cpp findStdlibDir): the shipped
    // .o travels with the tiecc binary, either beside it or under
    // src/runtime/ next to it.
    std::error_code ec;
    fs::path exe = fs::canonical("/proc/self/exe", ec);
    if (!ec) {
      fs::path p = exe.parent_path() / "td_runtime.o";
      if (fs::exists(p)) {
        cand = p.string();
      } else {
        p = exe.parent_path() / "src" / "runtime" / "td_runtime.o";
        if (fs::exists(p)) cand = p.string();
      }
    }
  }
  if (cand.empty() && fs::exists("src/runtime/td_runtime.o"))
    cand = "src/runtime/td_runtime.o";
  if (cand.empty()) return "";
  // Version binding: the shipped .o must be exactly the one this
  // tiecc expects. A stale or tampered file is PKG-433, never a
  // silent fallback (a host-gcc build is also caught here, and again
  // by the self-linker's PKG-436 on its TLSDESC relocs).
  std::vector<uint8_t> bytes;
  if (!ReadFile(cand, &bytes)) {
    ReportError(diags, "PKG-433",
                "预编运行时目标文件无法读取: " + cand);
    return "";
  }
  std::string got = sha256_hex(bytes.data(), bytes.size());
  if (got != kPrebuiltRuntimeSha256) {
    ReportError(diags, "PKG-433",
                "预编运行时目标文件 SHA-256 不匹配: " + cand +
                    "（期望 " +
                    std::string(kPrebuiltRuntimeSha256).substr(0, 16) +
                    "…，实际 " + got.substr(0, 16) +
                    "…；见 src/runtime/PREBUILT.md）");
    return "";
  }
  return cand;
}

const char kPrebuiltBuiltinsSha256[] =
    "b84550f269b6da3298ba549c823941c13c4faf713741b8bc4a9b761bf1b92963";

std::string FindPrebuiltBuiltins(Diagnostics& diags) {
  std::string cand;
  const char* env_a = std::getenv("TIEDIRECT_RT_BUILTINS_A");
  if (env_a != nullptr && env_a[0] != '\0') {
    cand = env_a;
  } else {
    const char* env_dir = std::getenv("TIEDIRECT_RUNTIME_DIR");
    if (env_dir != nullptr && env_dir[0] != '\0')
      cand = (fs::path(env_dir) / "libtd_rt_builtins.a").string();
  }
  if (cand.empty()) {
    // Exe-adjacent (mirrors FindPrebuiltRuntime): the shipped
    // archive travels with the tiecc binary, either beside it or
    // under src/runtime/ next to it.
    std::error_code ec;
    fs::path exe = fs::canonical("/proc/self/exe", ec);
    if (!ec) {
      fs::path p = exe.parent_path() / "libtd_rt_builtins.a";
      if (fs::exists(p)) {
        cand = p.string();
      } else {
        p = exe.parent_path() / "src" / "runtime" /
            "libtd_rt_builtins.a";
        if (fs::exists(p)) cand = p.string();
      }
    }
  }
  if (cand.empty() && fs::exists("src/runtime/libtd_rt_builtins.a"))
    cand = "src/runtime/libtd_rt_builtins.a";
  if (cand.empty()) return "";
  // Version binding, same as the prebuilt .o: a stale or tampered
  // file is PKG-433, never a silent fallback.
  std::vector<uint8_t> bytes;
  if (!ReadFile(cand, &bytes)) {
    ReportError(diags, "PKG-433",
                "预编 compiler-rt 归档无法读取: " + cand);
    return "";
  }
  std::string got = sha256_hex(bytes.data(), bytes.size());
  if (got != kPrebuiltBuiltinsSha256) {
    ReportError(diags, "PKG-433",
                "预编 compiler-rt 归档 SHA-256 不匹配: " + cand +
                    "（期望 " +
                    std::string(kPrebuiltBuiltinsSha256).substr(0, 16) +
                    "…，实际 " + got.substr(0, 16) +
                    "…；见 src/runtime/PREBUILT.md）");
    return "";
  }
  return cand;
}

const char kSystemSymbolsSha256[] =
    "d69645cec1bcec37757f6cbf36d4244ff8b3ca96d628ff44f547ffb4eb2fc02b";

namespace {
// The four libraries the shipped list covers (design §8.2 (a)), in
// canonical order: the provider map resolves a symbol present in more
// than one library to the first of these (the shipped list has none,
// verified at generation time).
const char* kSystemSymbolLibs[] = {"libc.so", "liblog.so", "libandroid.so",
                                    "libdl.so"};
bool IsSystemSymbolLib(const std::string& lib) {
  for (const char* l : kSystemSymbolLibs)
    if (lib == l) return true;
  return false;
}
}  // namespace

bool ParseSystemSymbolList(const std::vector<uint8_t>& bytes,
                           self_linker::SystemSymbolList* out,
                           std::string* error) {
  self_linker::SystemSymbolList parsed;
  std::string text(bytes.begin(), bytes.end());
  size_t pos = 0;
  size_t line_no = 0;
  while (pos <= text.size()) {
    size_t eol = text.find('\n', pos);
    if (eol == std::string::npos) eol = text.size();
    std::string line = text.substr(pos, eol - pos);
    ++line_no;
    pos = eol + 1;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.empty() || line[0] == '#') continue;
    size_t tab = line.find('\t');
    if (tab == std::string::npos || tab == 0 || tab + 1 >= line.size() ||
        line.find('\t', tab + 1) != std::string::npos) {
      *error = "系统库符号清单第 " + std::to_string(line_no) +
               " 行格式错误（应为 \"<库名>\\t<符号名>\"）";
      return false;
    }
    std::string lib = line.substr(0, tab);
    std::string sym = line.substr(tab + 1);
    if (!IsSystemSymbolLib(lib)) {
      *error = "系统库符号清单第 " + std::to_string(line_no) +
               " 行库名未知: " + lib;
      return false;
    }
    if (sym.find_first_of(" \t\r") != std::string::npos) {
      *error = "系统库符号清单第 " + std::to_string(line_no) +
               " 行符号名含空白: " + sym;
      return false;
    }
    if (!parsed.by_library[lib].insert(sym).second) {
      *error = "系统库符号清单第 " + std::to_string(line_no) +
               " 行重复条目: " + line;
      return false;
    }
  }
  if (parsed.by_library.empty()) {
    *error = "系统库符号清单为空";
    return false;
  }
  // Provider map: first library in canonical order wins (no overlaps
  // in the shipped list; this only guards a future list).
  for (const char* lib : kSystemSymbolLibs) {
    auto it = parsed.by_library.find(lib);
    if (it == parsed.by_library.end()) continue;
    for (const std::string& sym : it->second)
      if (parsed.provider.symbols.count(sym) == 0)
        parsed.provider.symbols[sym] = lib;
  }
  *out = std::move(parsed);
  return true;
}

bool LoadSystemSymbolList(self_linker::SystemSymbolList* out,
                          Diagnostics& diags) {
  std::string cand;
  const char* env_file = std::getenv("TIEDIRECT_SYSTEM_SYMBOLS");
  if (env_file != nullptr && env_file[0] != '\0') {
    cand = env_file;
  } else {
    const char* env_dir = std::getenv("TIEDIRECT_RUNTIME_DIR");
    if (env_dir != nullptr && env_dir[0] != '\0')
      cand = (fs::path(env_dir) / "system_symbols.txt").string();
  }
  if (cand.empty()) {
    // Exe-adjacent (mirrors FindPrebuiltRuntime): the shipped list
    // travels with the tiecc binary, either beside it or under
    // src/runtime/ next to it.
    std::error_code ec;
    fs::path exe = fs::canonical("/proc/self/exe", ec);
    if (!ec) {
      fs::path p = exe.parent_path() / "system_symbols.txt";
      if (fs::exists(p)) {
        cand = p.string();
      } else {
        p = exe.parent_path() / "src" / "runtime" / "system_symbols.txt";
        if (fs::exists(p)) cand = p.string();
      }
    }
  }
  if (cand.empty() && fs::exists("src/runtime/system_symbols.txt"))
    cand = "src/runtime/system_symbols.txt";
  if (cand.empty()) {
    ReportError(diags, kErrSystemSymbolList,
                "系统库符号清单缺失：未找到 system_symbols.txt "
                "（或设置 TIEDIRECT_SYSTEM_SYMBOLS / "
                "TIEDIRECT_RUNTIME_DIR；见 src/runtime/PREBUILT.md）");
    return false;
  }
  std::vector<uint8_t> bytes;
  if (!ReadFile(cand, &bytes)) {
    ReportError(diags, kErrSystemSymbolList,
                "系统库符号清单无法读取: " + cand);
    return false;
  }
  std::string got = sha256_hex(bytes.data(), bytes.size());
  if (got != kSystemSymbolsSha256) {
    ReportError(diags, kErrSystemSymbolList,
                "系统库符号清单 SHA-256 不匹配: " + cand + "（期望 " +
                    std::string(kSystemSymbolsSha256).substr(0, 16) +
                    "…，实际 " + got.substr(0, 16) +
                    "…；见 src/runtime/PREBUILT.md）");
    return false;
  }
  std::string error;
  if (!ParseSystemSymbolList(bytes, out, &error)) {
    ReportError(diags, kErrSystemSymbolList, error);
    return false;
  }
  return true;
}

std::vector<uint8_t> linkObjectsToSharedLibrary(
    const std::vector<std::vector<uint8_t>>& objects,
    const LinkOptions& opts, Diagnostics& diags) {
  LinkerConfig config;
  // L-7: the APK .so default path is the self-linker — no NDK, no
  // subprocess. NDK discovery below runs only for the explicit .c
  // escape hatch (TIEDIRECT_RUNTIME_C), which still needs a C
  // compiler + link driver because the self-linker cannot compile C.
  // Console executables (shared_library=false) still use the host
  // gcc, for host/qemu-side runs.
  const char* env = std::getenv("TIEDIRECT_RUNTIME_C");
  if (env != nullptr && env[0] != '\0') {
    if (opts.shared_library) {
      // D-INT-24：the hatch links a bionic .so. Host gcc would emit
      // libc.so.6 + GLIBC_* symbols the device cannot load; the
      // stage-1 silent host-gcc fallback was the root cause of that
      // bug, so a missing NDK is a hard failure here, never a
      // fallback.
      std::string ndk = FindAndroidNdk();
      if (ndk.empty()) {
        ReportError(diags, "PKG-433",
                    "未找到 Android NDK：APK .so 必须用 NDK clang 链接"
                    "（bionic），宿主 gcc 链出的 libc.so.6 产物真机无法"
                    "加载。请设 ANDROID_NDK_HOME 或安装 NDK r27");
        return {};
      }
      // wrapper 的 API 级别取 minSdk；r27c 的 wrapper 只到 35（无 36），
      // 最低 21。minSdk 超出范围时夹到 [21, 35]（与插件编 bionic
      // aster 时“r27c 无 36、用 35”的处理一致）。
      int api = opts.min_sdk;
      if (api < 21) api = 21;
      if (api > 35) api = 35;
      fs::path bin = fs::path(ndk) / "toolchains/llvm/prebuilt" /
                     "linux-x86_64/bin";
      std::string clang =
          (bin / ("aarch64-linux-android" + std::to_string(api) +
                  "-clang"))
              .string();
      if (!fs::exists(clang)) {
        ReportError(diags, "PKG-433",
                    "NDK 缺少链接驱动: " + clang);
        return {};
      }
      config.ndk_path = ndk;
      config.cc = clang;
      config.strip_cmd = (bin / "llvm-strip").string();
    }
    config.runtime_c_path = env;
  } else if (opts.shared_library) {
    // L-5: APK path — the prebuilt .o replaces the .c. Otherwise the
    // prebuilt .o is looked up, and a missing one is PKG-433 (no
    // fallback to compiling the .c on this path). L-7: the .o then
    // goes to the self-linker inside link_objects.
    std::string rt_o = FindPrebuiltRuntime(diags);
    if (diags.has_errors()) return {};  // hash mismatch -> PKG-433
    if (!rt_o.empty()) {
      config.runtime_o_path = rt_o;
    } else {
      // No prebuilt .o: error only if an object actually needs a td_*
      // symbol; otherwise link without a runtime.
      bool needs_runtime = false;
      for (const auto& obj : objects) {
        for (const auto& sym : elf_undefined_symbols(obj)) {
          if (sym.rfind("td_", 0) == 0) {
            needs_runtime = true;
            break;
          }
        }
        if (needs_runtime) break;
      }
      if (needs_runtime) {
        ReportError(diags, "PKG-433",
                    "预编运行时目标文件缺失：未找到 td_runtime.o "
                    "（或设置 TIEDIRECT_RUNTIME_O / "
                    "TIEDIRECT_RUNTIME_DIR）");
        return {};
      }
      config.runtime_c_path = "__none__";
    }
  } else if (fs::exists("src/runtime/td_runtime.c")) {
    // The console path (shared_library=false, host gcc) keeps the
    // old .c lookup: the prebuilt .o is Android/bionic-only.
    config.runtime_c_path = "src/runtime/td_runtime.c";
  } else {
    // No runtime file: error only if an object actually needs a td_*
    // symbol; otherwise link without a runtime.
    bool needs_runtime = false;
    for (const auto& obj : objects) {
      for (const auto& sym : elf_undefined_symbols(obj)) {
        if (sym.rfind("td_", 0) == 0) {
          needs_runtime = true;
          break;
        }
      }
      if (needs_runtime) break;
    }
    if (needs_runtime) {
      ReportError(diags, "PKG-433",
                  "运行时源文件缺失：未找到 src/runtime/td_runtime.c "
                  "（或设置 TIEDIRECT_RUNTIME_C）");
      return {};
    }
    config.runtime_c_path = "__none__";
  }
  fs::path empty_c;
  if (config.runtime_c_path == "__none__" && !opts.shared_library) {
    // Console without a runtime object: the subprocess driver still
    // needs a (possibly empty) translation unit to compile. The APK
    // path keeps the "__none__" sentinel: link_objects routes it to
    // the self-linker, which simply links without a runtime object
    // (no temp file, no compile).
    // NOTE: this branch is reached only when no td_* symbol is used.
    empty_c = fs::temp_directory_path() / "tiedirect-empty-rt.c";
    if (!WriteFileText(empty_c, "/* no runtime needed */\n")) {
      ReportError(diags, "PKG-431", "临时空运行时写盘失败");
      return {};
    }
    config.runtime_c_path = empty_c.string();
  }
  std::vector<uint8_t> result = link_objects(objects, config, opts, diags);
  if (!empty_c.empty()) {
    std::error_code ec;
    fs::remove(empty_c, ec);
  }
  return result;
}

}  // namespace tiedirect
