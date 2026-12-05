// cmd_build.cpp — tiecc build / build-apk 实现（STAGE1-DESIGN.md §7.3/§7.4）。
//
// 执行流：读工程配置 → 参数校验 → 收集源文件 → Compilation 管线
// （词法/解析/语义/HIR/IR → 原生后端 → 链接 → Manifest → 打包）
// → 构建小结。--verbose 的每行输出后立即刷盘（std::endl / flush）。
//
// 缺省值（§0.4 S-7 与 §7.3）：build 默认 --no-strip、gc-sections 关；
// build-apk 默认 --strip、gc-sections 开；显式参数覆盖缺省。
#include "cmd_build.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#include "cmd_new.h"  // ensureDebugKeystore
#include "common/carrier_kind.h"  // D-INT-80：--carrier 校验
#include "driver.h"
#include "options.h"

namespace tiedirect {
namespace {

namespace fs = std::filesystem;

void printCliError(const std::string& code, const std::string& message,
                   const std::string& hint = "") {
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = code;
  d.message = message;
  d.hint = hint;
  // Hint 须默认可见（§7.1；main.cpp 同款 true）。此前传 false，
  // CLI-301 的“已知能力名”列表永远打不出来。
  printDiagnostic(d, true);
}

void printCliWarning(const std::string& code, const std::string& message) {
  Diagnostic d;
  d.level = Diagnostic::Level::Warning;
  d.code = code;
  d.message = message;
  printDiagnostic(d, false);
}

// --verbose 行：立即刷盘（Aster 的教训：verbose 行须刷盘，否则崩溃时日志丢失）。
void vlog(bool verbose, const std::string& line) {
  if (verbose) std::cout << line << std::endl;
}

bool parseIntArg(const std::string& s, int& out) {
  if (s.empty()) return false;
  size_t i = 0;
  if (s[0] == '-') i = 1;
  if (i >= s.size()) return false;
  for (; i < s.size(); ++i) {
    if (!std::isdigit(static_cast<unsigned char>(s[i]))) return false;
  }
  try {
    out = std::stoi(s);
  } catch (...) {
    return false;
  }
  return true;
}

// 参数解析。成功返回 0；失败已打印诊断并返回退出码（2 用法 / 1 构建类）。
int parseBuildArgs(const std::vector<std::string>& args, bool apk,
                   BuildOptions& bo) {
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    auto needValue = [&](const std::string& flag, std::string& dst) -> int {
      if (i + 1 >= args.size()) {
        printCliError("CLI-001", flag + " 缺参数值", "用法见 tiecc " +
                        std::string(apk ? "build-apk" : "build") + " --help");
        return 2;
      }
      dst = args[++i];
      return 0;
    };
    if (a == "--help" || a == "-h") {
      printBuildHelp(apk);
      return -1;  // 特殊值：已打印帮助，调用方直接返回 0
    } else if (a == "--verbose") {
      bo.verbose = true;
    } else if (a == "--release") {
      bo.release = true;
    } else if (a == "--no-registry-sharing") {
      bo.no_registry_sharing = true;
    } else if (a == "--strip") {
      bo.strip = TriState::On;
    } else if (a == "--no-strip") {
      bo.strip = TriState::Off;
    } else if (a == "--gc-sections") {
      bo.gc_sections = TriState::On;
    } else if (a == "--no-gc-sections") {
      bo.gc_sections = TriState::Off;
    } else if (a == "--sign") {
      bo.sign = true;
    } else if (a == "--no-sign") {
      bo.sign = false;
    } else if (a == "--project") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.project_dir = v;
    } else if (a == "--out") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.out_dir = v;
    } else if (a == "--abi") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.abi = v;
    } else if (a == "--jobs") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      if (!parseIntArg(v, bo.jobs)) {
        printCliError("CLI-001", "--jobs 值非法：" + v, "用法：--jobs 1");
        return 2;
      }
    } else if (a == "--language") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.language = v;
    } else if (a == "--gc-keep") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      for (const auto& s : splitCommaList(v)) bo.gc_keep.push_back(s);
    } else if (a == "--capability") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      for (const auto& s : splitCommaList(v)) bo.capabilities.push_back(s);
    } else if (a == "--keystore") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.keystore = v;
    } else if (a == "--key-alias") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.key_alias = v;
    } else if (a == "--android-jar") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.android_jar = v;
    } else if (a == "--carrier") {
      // D-INT-80：载体种类（activity|native，默认 native）。只记值，
      // 合法性由 validateBuildArgs 校验（CLI-001）。
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.carrier = v;
    } else if (a == "--no-multidex") {
      bo.no_multidex = true;
    } else if (a == "--multidex-keep") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.multidex_keep = v;
    } else if (a == "--keystore-password-file") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      bo.keystore_password_file = v;
    } else if (a == "--page-size") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      if (!parseIntArg(v, bo.page_size)) {
        printCliError("CLI-001", "--page-size 值非法：" + v,
                      "只接受 4096 或 16384");
        return 2;
      }
    } else if (a == "--min-sdk") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      if (!parseIntArg(v, bo.min_sdk)) {
        printCliError("CLI-001", "--min-sdk 值非法：" + v, "只接受整数");
        return 2;
      }
    } else if (a == "--target-sdk") {
      std::string v;
      int rc = needValue(a, v);
      if (rc != 0) return rc;
      if (!parseIntArg(v, bo.target_sdk)) {
        printCliError("CLI-001", "--target-sdk 值非法：" + v, "只接受整数");
        return 2;
      }
    } else if (a.rfind("-", 0) == 0) {
      Diagnostic d;
      d.code = "CLI-001";
      d.message = "未知参数 " + a;
      std::string sug = closestWord(
          a,
          {"--project", "--out", "--abi", "--release", "--verbose", "--jobs",
           "--language", "--no-registry-sharing", "--strip", "--no-strip",
           "--gc-sections", "--no-gc-sections", "--gc-keep", "--capability",
           "--keystore", "--key-alias", "--keystore-password-file",
           "--android-jar", "--no-multidex", "--multidex-keep",
           "--page-size", "--min-sdk", "--target-sdk", "--sign", "--no-sign",
           "--carrier", "--help"});
      if (!sug.empty()) d.hint = "是否指 " + sug + "？";
      printDiagnostic(d, true);  // CLI-001 的“是否指”提示须默认可见（§7.1）
      return 2;
    } else {
      printCliError("CLI-001", "build 不接受位置参数：" + a,
                    "工程目录用 --project 指定");
      return 2;
    }
  }
  return 0;
}

// 参数校验（用法类 → 2；构建类 → 1）。顺序：先报用法错，再报构建错。
int validateBuildArgs(const BuildOptions& bo, bool apk,
                      const ProjectConfig& cfg) {
  // W7: --multidex-keep 与 --no-multidex 同用报 CLI-304（keep 文件在
  // 不分包时无意义，设计 §8.1）。
  if (bo.no_multidex && !bo.multidex_keep.empty()) {
    printCliError("CLI-304",
                  "--multidex-keep 与 --no-multidex 不能同用",
                  "keep 文件只在分包时有意义；去掉其中一个选项");
    return 2;
  }
  // D-INT-80：--carrier 只接受 activity|native（空 = 默认 native）。
  if (!bo.carrier.empty()) {
    CarrierKind kind;
    if (!carrier_kind_from_string(bo.carrier, &kind)) {
      printCliError("CLI-001", "--carrier 值非法：" + bo.carrier,
                    "只接受 activity|native");
      return 2;
    }
  }
  if (bo.jobs > 1) {
    printCliError("CLI-036", "--jobs > 1：第 1 阶段只支持串行构建",
                  "并行编译是第 4 阶段的事");
    return 2;
  }
  if (bo.jobs < 1) {
    printCliError("CLI-001", "--jobs 值非法：须 >= 1", "用法：--jobs 1");
    return 2;
  }
  if (bo.abi != "arm64-v8a") {
    printCliError("CLI-031", "--abi 值不支持：" + bo.abi,
                  "第 1 阶段只支持 arm64-v8a");
    return 2;
  }
  std::string lang = bo.language.empty() ? cfg.language : bo.language;
  if (lang == "en") {
    Diagnostic d;
    d.code = "TD-F-505";
    d.message = "暂不支持：英文模式（第 1 阶段只支持中文）";
    d.hint = "去掉 --language en，或改用 --language zh";
    printDiagnostic(d, false);
    return 1;
  }
  if (lang != "zh") {
    printCliError("CLI-033", "--language 值非法：" + lang, "只接受 zh|en");
    return 2;
  }
  for (const auto& cap : bo.capabilities) {
    if (!isKnownCapability(cap)) {
      // W8 (D-CLI-4, S2-N28): --capability walks the single table
      // (capabilities.def via isKnownCapability); unknown names are
      // CLI-301 with the usable list attached.
      printCliError("CLI-301", "未知能力名：" + cap,
                    "已知能力名：" + knownCapabilitiesList());
      return 2;
    }
  }
  if (bo.page_size != 4096 && bo.page_size != 16384) {
    printCliError("CLI-001",
                  "--page-size 值非法：" + std::to_string(bo.page_size),
                  "只接受 4096 或 16384");
    return 2;
  }
  int min_sdk = bo.min_sdk >= 0 ? bo.min_sdk : cfg.min_sdk;
  int target_sdk = bo.target_sdk >= 0 ? bo.target_sdk : cfg.target_sdk;
  if (min_sdk < 26) {
    printCliError("CLI-001",
                  "--min-sdk 值非法：" + std::to_string(min_sdk),
                  "第 1 阶段下限为 26");
    return 2;
  }
  if (min_sdk > target_sdk) {
    printCliError("CLI-001", "min-sdk 大于 target-sdk",
                  "检查工程配置或 --min-sdk/--target-sdk");
    return 2;
  }
  // W8 (S2-N29, CLI-302): --no-sign conflicts with an explicit signing
  // identity (--keystore picks the keystore, --key-alias picks the
  // certificate entry; there is no --cert flag). Checked before the
  // release rule: the specific conflict wins over the generic one.
  if (!bo.sign && (!bo.keystore.empty() || !bo.key_alias.empty())) {
    printCliError("CLI-302",
                  "--no-sign 与 --keystore/--key-alias 同用（冲突：又要"
                  "外部密钥又不要签名）",
                  "去掉 --no-sign，或去掉 --keystore 与 --key-alias");
    return 2;
  }
  if (bo.release && !bo.sign) {
    printCliError("CLI-001", "release APK 不可 --no-sign",
                  "release APK 无签名无法发布");
    return 2;
  }
  if (apk && bo.release && (bo.keystore.empty() || bo.key_alias.empty())) {
    printCliError("PKG-421", "--release 须同时给 --keystore 与 --key-alias",
                  "编译器绝不代造 release 密钥");
    return 1;
  }
  if (apk && bo.release && !bo.keystore.empty() &&
      !fs::is_regular_file(bo.keystore)) {
    printCliError("PKG-423", "keystore 不存在：" + bo.keystore,
                  "检查 --keystore 路径");
    return 1;
  }
  if (!bo.keystore_password_file.empty()) {
    std::error_code ec;
    auto perms = fs::status(bo.keystore_password_file, ec).permissions();
    if (!ec &&
        (perms & (fs::perms::group_read | fs::perms::group_write |
                  fs::perms::others_read | fs::perms::others_write)) !=
            fs::perms::none) {
      printCliWarning("PKG-491", "密码文件权限大于 0600：" +
                                     bo.keystore_password_file);
    }
  }
  return 0;
}

// 收集源文件：工程 src/ 下全部 .t 与 .d.t（递归、字典序）+ [files] 节
// 列出的文件 + 标准库 stdlib/*.t（排在工程源文件之前）。
std::vector<std::string> collectSources(const std::string& project_dir,
                                        const std::string& stdlib_dir,
                                        const ProjectConfig& cfg) {
  std::vector<std::string> out;
  auto addFile = [&out](const fs::path& p) {
    std::string s = fs::absolute(p).string();
    if (std::find(out.begin(), out.end(), s) == out.end()) out.push_back(s);
  };
  if (!stdlib_dir.empty()) {
    std::vector<fs::path> libs;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(stdlib_dir, ec)) {
      if (e.is_regular_file() && e.path().extension() == ".t") {
        libs.push_back(e.path());
      }
    }
    std::sort(libs.begin(), libs.end());
    for (const auto& p : libs) addFile(p);
  }
  fs::path src_dir = fs::path(project_dir) / "src";
  std::vector<fs::path> found;
  std::error_code ec;
  if (fs::is_directory(src_dir)) {
    for (const auto& e : fs::recursive_directory_iterator(src_dir, ec)) {
      if (e.is_regular_file() && e.path().extension() == ".t") {
        found.push_back(e.path());
      }
    }
  }
  std::sort(found.begin(), found.end());
  for (const auto& p : found) addFile(p);
  for (const auto& kv : cfg.files) {
    fs::path p = fs::path(project_dir) / kv.first;
    if (fs::is_regular_file(p)) addFile(p);
  }
  return out;
}

void printSummary(const BuildSummary& s, bool apk, const BuildOptions& bo) {
  std::cout << "[build] 完成：" << s.output_path << std::endl;
  if (apk) {
    std::cout << "[build] 体积：APK " << s.apk_bytes << " 字节（.so "
              << s.so_bytes << " 字节，Manifest " << s.manifest_bytes
              << " 字节）" << std::endl;
  } else {
    std::cout << "[build] 体积：可执行文件 " << s.so_bytes << " 字节"
              << std::endl;
  }
  std::cout << "[build] 编译：" << s.files_compiled << " 个文件，"
            << s.files_reused << " 个复用缓存，" << s.files_new
            << " 个新编；耗时 " << s.compile_seconds << " 秒" << std::endl;
  std::cout << "[build] 链接：" << s.link_seconds << " 秒；打包："
            << s.package_seconds << " 秒；签名："
            << (s.sign_seconds > 0
                    ? std::to_string(s.sign_seconds) + " 秒"
                    : "含在打包内")
            << "；自验：" << (s.self_check_passed ? "通过" : "跳过")
            << std::endl;
  std::cout << "[build] SHA-256：" << s.sha256 << std::endl;
  std::cout << "[build] 总耗时：" << s.total_seconds << " 秒" << std::endl;
  (void)bo;
}

}  // namespace

void printBuildHelp(bool apk) {
  std::cout << "用法：tiecc " << (apk ? "build-apk" : "build")
            << " [--project <目录>] [--out <目录>] [--abi arm64-v8a]\n"
            << "            [--release] [--verbose] [--jobs 1] "
               "[--language zh|en]\n"
            << "            [--no-registry-sharing] [--strip|--no-strip]\n"
            << "            [--gc-sections|--no-gc-sections] "
               "[--gc-keep <符号>[,...]]\n"
            << "            [--capability <能力名> ...]\n";
  if (apk) {
    std::cout
        << "            [--keystore <路径> --key-alias <别名>]\n"
        << "            [--keystore-password-file <文件>] "
           "[--page-size 4096|16384]\n"
        << "            [--min-sdk N] [--target-sdk N] [--sign|--no-sign]\n"
        << "            [--android-jar <路径>]\n"
        << "            [--no-multidex] [--multidex-keep <文件>]\n"
        << "            [--carrier activity|native]\n";
  }
  std::cout << "  缺省：build 用 --no-strip、--no-gc-sections；build-apk 用 "
               "--strip、--gc-sections\n"
            << "  产物：" << (apk ? "<out>/<工程名>.apk"
                                  : "<out>/<工程名>（控制台可执行文件）")
            << "\n";
}

int runBuild(const std::vector<std::string>& args, bool apk) {
  BuildOptions bo;
  bo.strip = apk ? TriState::On : TriState::Off;
  bo.gc_sections = apk ? TriState::On : TriState::Off;
  int rc = parseBuildArgs(args, apk, bo);
  if (rc == -1) return 0;  // --help
  if (rc != 0) return rc;

  ProjectConfig cfg;
  std::string cfg_error;
  if (!loadProjectConfig(bo.project_dir, cfg, cfg_error)) {
    printCliError("CLI-002", cfg_error, "用 tiecc new 建工程，或用 --project 指定工程目录");
    return 2;
  }
  if (cfg.has_dependencies_section) {
    printCliWarning("CLI-041", "依赖声明已移至源码 @外部依赖库，工程文件 [dependencies] 节被忽略");
  }
  rc = validateBuildArgs(bo, apk, cfg);
  if (rc != 0) return rc;

  // 生效的语言与 SDK（--language/--min-sdk/--target-sdk 覆盖工程配置）。
  if (!bo.language.empty()) cfg.language = bo.language;
  if (bo.min_sdk >= 0) cfg.min_sdk = bo.min_sdk;
  if (bo.target_sdk >= 0) cfg.target_sdk = bo.target_sdk;
  if (!isValidPackageName(cfg.package)) {
    printCliError("MFT-311", "包名非法：" + cfg.package,
                  "包名须为 [a-zA-Z][a-zA-Z0-9_]*(\\.[a-zA-Z][a-zA-Z0-9_]*)+，至少两段");
    return 1;
  }

  std::string out_dir = bo.out_dir.empty()
                            ? (fs::path(bo.project_dir) / "out").string()
                            : bo.out_dir;
  std::error_code ec;
  fs::create_directories(out_dir, ec);
  if (ec) {
    printCliError("CLI-003", "无法创建输出目录：" + out_dir);
    return 2;
  }
  {
    // 可写性探测（CLI-003）：建一个临时文件再删掉。
    fs::path probe = fs::path(out_dir) / ".tiecc-write-probe";
    std::ofstream test(probe, std::ios::binary | std::ios::trunc);
    if (!test) {
      printCliError("CLI-003", "输出目录不可写：" + out_dir);
      return 2;
    }
    test.close();
    fs::remove(probe, ec);
  }

  vlog(bo.verbose, "[build] 工程：" + fs::absolute(bo.project_dir, ec).string());
  vlog(bo.verbose, "[build] 输出目录：" + out_dir);

  // debug build-apk：首次自动生成调试密钥，之后复用（§6.5；TIEKEY1
  // 格式，与 Packaging::build_apk 的加载口径一致）。--no-sign 时不建
  // 密钥（S2-N29：未签名构建不产生任何密钥材料）。
  if (apk && !bo.release && bo.sign) {
    std::string ks_error;
    if (!ensureDebugKeystore(bo.project_dir, bo.verbose, ks_error)) {
      printCliError("PKG-423", ks_error, "检查磁盘写入权限后重试");
      return 1;
    }
  }

  // release 口令解析（§7.4）：密码文件 > TIECC_KEYSTORE_PASSWORD 环境
  // 变量 > 空。永不接受命令行明文口令；密码文件读失败即报错，不静默用
  // 空口令。解析结果经 BuildOptions.keystore_password 交给 Packaging
  // 的 SigningConfig（PKG-1 已冻结为 set_signing_config）。
  if (apk && bo.release) {
    if (!bo.keystore_password_file.empty()) {
      std::ifstream in(bo.keystore_password_file);
      if (!in) {
        printCliError("PKG-423",
                      "无法读取密码文件：" + bo.keystore_password_file);
        return 1;
      }
      std::getline(in, bo.keystore_password);
      if (!bo.keystore_password.empty() &&
          bo.keystore_password.back() == '\r') {
        bo.keystore_password.pop_back();  // Windows 行尾文件
      }
    } else if (const char* env = std::getenv("TIECC_KEYSTORE_PASSWORD")) {
      bo.keystore_password = env;
    }
  }

  std::string stdlib_dir = Compilation::findStdlibDir("");
  if (stdlib_dir.empty()) {
    vlog(bo.verbose, "[build] 未找到标准库目录（TIECC_STDLIB 未设且可执行文件旁无 stdlib/），只编工程源文件");
  } else {
    vlog(bo.verbose, "[build] 标准库：" + stdlib_dir);
  }
  std::vector<std::string> sources =
      collectSources(bo.project_dir, stdlib_dir, cfg);
  if (sources.empty()) {
    printCliError("CLI-001", "工程 src/ 下无 .t 源文件",
                  "检查工程目录，或用 tiecc new 建工程");
    return 2;
  }
  vlog(bo.verbose,
       "[build] 源文件：" + std::to_string(sources.size()) + " 个");

  DriverOptions opts;
  opts.config = cfg;
  opts.build = bo;
  opts.apk = apk;
  opts.stdlib_dir = stdlib_dir;
  opts.sources = sources;
  opts.out_dir = out_dir;
  opts.output_name = cfg.name;
  Compilation compilation(std::move(opts));
  rc = apk ? compilation.run_build_apk() : compilation.run_build();
  if (rc != 0) {
    if (bo.verbose) {
      printAllErrors(compilation.diagnostics(), true);
    } else {
      printFirstError(compilation.diagnostics(), false);
    }
    return rc;
  }
  printSummary(compilation.summary(), apk, bo);
  if (apk && !bo.sign) {
    // S2-N29: the unsigned APK cannot be installed; that is expected
    // behaviour, not a bug. Plain warning line (no diagnostic code).
    std::cerr << "warning: unsigned APK cannot be installed (use --no-sign "
                 "only for inspection)"
              << std::endl;
  }
  return 0;
}

}  // namespace tiedirect
