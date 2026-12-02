// cmd_new.cpp — tiecc new 实现（STAGE1-DESIGN.md §7.2）。
//
// 生成内容：tiedirect.proj、src/main.t（问候程序骨架）、.gitignore；
// --apk 时另生成 .tie/debug.keystore（调试密钥，生成规则见 §6.5）。
// 密钥格式已冻结为打包组 TIEKEY1（src/packaging/signer.h）：用其
// generate_rsa_key + save_keystore（空口令）生成，与 Packaging::build_apk
// 的 load_keystore("", ...) 完全一致（D-CLI-6 已解决）。packaging 未落
// 盘时退回 keytool JKS / openssl PKCS#12（临时格式；build-apk 会以
// PKG-423 拒收，见 signer.h 头注——仅作占位，不可用于真构建）。
#include "cmd_new.h"

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>

#if __has_include("../packaging/signer.h")
#include "../packaging/signer.h"
#define TIECC_HAVE_PACKAGING_SIGNER 1
#endif

#include "cmd_verify_apk.h"  // tieccSha256（回退路径的文件指纹用）
#include "options.h"

namespace tiedirect {
namespace {

namespace fs = std::filesystem;

#if !defined(TIECC_HAVE_PACKAGING_SIGNER)
// 回退路径（packaging 未落盘时）的 keytool 口令约定。
const char* kDebugKeystorePassword = "tiecc-debug";
#endif

void printCliError(const std::string& code, const std::string& message,
                   const std::string& hint = "") {
  std::cerr << "tiecc: " << code << ": " << message << "\n";
  if (!hint.empty()) std::cerr << "  提示：" << hint << "\n";
  std::cerr << std::flush;
}

bool writeTextFile(const fs::path& path, const std::string& content) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out << content;
  return static_cast<bool>(out);
}

// shell 单引号包裹（防路径含空格/特殊字符；' 本身转义为 '\''）。
std::string shellQuote(const std::string& s) {
  std::string out = "'";
  for (char c : s) {
    if (c == '\'') {
      out += "'\\''";
    } else {
      out += c;
    }
  }
  out += "'";
  return out;
}

int runCommandQuiet(const std::string& cmd) {
  std::string full = cmd + " >/dev/null 2>&1";
  return std::system(full.c_str());
}

#if !defined(TIECC_HAVE_PACKAGING_SIGNER)
// 回退路径收尾（见下）：文件字节 SHA-256 前 16 位作指纹。
bool finishFallbackKeystore(const fs::path& keystore_path,
                            std::string* fingerprint_out);
#endif

// 调试密钥生成。成功返回 true，并把证书指纹前 16 位写进 *fingerprint_out
//（TIEKEY1 路径为证书 SHA-256 前 16 位，与 --verbose 的指纹口径一致；
// 回退路径为 keystore 文件字节 SHA-256 前 16 位）。
bool generateDebugKeystore(const fs::path& keystore_path, bool verbose,
                           std::string* fingerprint_out) {
#if defined(TIECC_HAVE_PACKAGING_SIGNER)
  // 首选：打包组 TIEKEY1（RSA 2048、自签证书 30 年、别名 tie-debug、
  // 空口令；生成一次约 15–20 秒，每个工程只付一次）。
  Diagnostics diags;
  RsaKeyPair key;
  if (!generate_rsa_key(2048, "tie-debug", "CN=TieDirect Debug, O=TieDirect",
                        &key, diags)) {
    if (verbose) {
      std::cerr << "[new] 调试密钥生成失败：RSA 密钥生成失败\n" << std::flush;
    }
    return false;
  }
  if (!save_keystore(keystore_path.string(), key, "", diags)) {
    if (verbose) {
      std::cerr << "[new] 调试密钥生成失败：TIEKEY1 写盘失败\n" << std::flush;
    }
    return false;
  }
  if (fingerprint_out != nullptr) {
    *fingerprint_out = key_fingerprint_hex(key).substr(0, 16);
  }
  return true;
#else
  // 回退（packaging 未落盘时）：keytool JKS 优先，openssl PKCS#12 次之。
  // 注意：此格式 build-apk 会以 PKG-423 拒收，仅作占位。
  std::string ks = shellQuote(keystore_path.string());
  // keytool（JKS；JDK 17，-validity 10950 天 ≈ 30 年，别名 tie-debug）。
  std::string keytool_cmd =
      "keytool -genkeypair -alias tie-debug -keyalg RSA -keysize 2048 "
      "-validity 10950 -dname " +
      shellQuote("CN=TieDirect Debug, O=TieDirect") + " -keystore " + ks +
      " -storetype JKS -storepass " + shellQuote(kDebugKeystorePassword) +
      " -keypass " + shellQuote(kDebugKeystorePassword) + " -noprompt";
  if (runCommandQuiet(keytool_cmd) == 0 &&
      fs::is_regular_file(keystore_path)) {
    return finishFallbackKeystore(keystore_path, fingerprint_out);
  }
  // openssl 次选：自签证书 → PKCS#12。
  fs::path tmp_key = keystore_path.parent_path() / "debug.key.tmp";
  fs::path tmp_crt = keystore_path.parent_path() / "debug.crt.tmp";
  std::string req_cmd =
      "openssl req -x509 -newkey rsa:2048 -keyout " +
      shellQuote(tmp_key.string()) + " -out " + shellQuote(tmp_crt.string()) +
      " -days 10950 -nodes -subj " + shellQuote("/CN=TieDirect Debug/O=TieDirect");
  std::string pkcs_cmd = "openssl pkcs12 -export -out " + ks + " -inkey " +
                         shellQuote(tmp_key.string()) + " -in " +
                         shellQuote(tmp_crt.string()) +
                         " -name tie-debug -passout pass:" +
                         shellQuote(kDebugKeystorePassword);
  bool ok = runCommandQuiet(req_cmd) == 0 && runCommandQuiet(pkcs_cmd) == 0 &&
            fs::is_regular_file(keystore_path);
  std::error_code ec;
  fs::remove(tmp_key, ec);
  fs::remove(tmp_crt, ec);
  if (!ok) {
    if (verbose) {
      std::cerr << "[new] 调试密钥生成失败：本机无 keytool 或 openssl\n"
                << std::flush;
    }
    return false;
  }
  return finishFallbackKeystore(keystore_path, fingerprint_out);
#endif
}

// 回退路径收尾：文件字节 SHA-256 前 16 位作指纹。
#if !defined(TIECC_HAVE_PACKAGING_SIGNER)
bool finishFallbackKeystore(const fs::path& keystore_path,
                            std::string* fingerprint_out) {
  if (fingerprint_out != nullptr) {
    std::ifstream in(keystore_path, std::ios::binary);
    std::string content((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
    *fingerprint_out = tieccSha256(
        reinterpret_cast<const uint8_t*>(content.data()), content.size())
                           .substr(0, 16);
  }
  return true;
}
#endif

std::string greetingMainT(const std::string& package_segment) {
  return "// tiedirect:language=zh\n"
         "包名 示例." +
         package_segment +
         "\n"
         "\n"
         "导入 结绳.安卓\n"
         "\n"
         "类 主窗口: 活动\n"
         "    变量 问候框: 文本框\n"
         "\n"
         "    事件 主窗口:创建完毕()\n"
         "        文本.输出(\"你好 TieDirect\")\n"
         "    结束 事件\n"
         "结束 类\n";
}

// 权限演示骨架（设计 §8.1；W10）。广播动作取工程包名 + ".PING"
// （S2-N21），与 V7 的 `adb shell am broadcast -a <包名>.PING` 对应。
// 注意：设计 §8.1 的 `"权限结果 " + ... + 已授予 + ...` 形因 `+` 只接受
// 文本 + 文本（TD-F-302）写不成，改用 如果/否则 分支拼三条固定串，
// logcat 文本与 §8.1/§8.3 的 V4/V5 口径逐字一致。
std::string permissionDemoMainT(const std::string& package_segment,
                                const std::string& package) {
  return "// tiedirect:language=zh\n"
         "包名 示例." +
         package_segment +
         "\n"
         "\n"
         "导入 结绳.安卓\n"
         "\n"
         "@附加权限(\"android.permission.CAMERA\")\n"
         "类 权限演示 : 活动\n"
         "    事件 权限演示:创建完毕()\n"
         "        注册广播接收器(\"" +
         package +
         ".PING\")\n"
         "        请求权限(\"android.permission.CAMERA\")\n"
         "    结束 事件\n"
         "\n"
         "    事件 权限演示:申请权限完毕(权限名: 文本, 已授予: 逻辑型, "
         "永久拒绝: 逻辑型)\n"
         "        如果 已授予 则\n"
         "            文本.输出(\"权限结果 \" + 权限名 + \" 真 假\")\n"
         "        否则 永久拒绝 则\n"
         "            文本.输出(\"权限结果 \" + 权限名 + \" 假 真\")\n"
         "        否则\n"
         "            文本.输出(\"权限结果 \" + 权限名 + \" 假 假\")\n"
         "        结束 如果\n"
         "    结束 事件\n"
         "\n"
         "    事件 权限演示:获得广播(动作: 文本, 意图: Intent)\n"
         "        文本.输出(\"广播 \" + 动作)\n"
         "    结束 事件\n"
         "结束 类\n";
}

}  // namespace

bool ensureDebugKeystore(const std::string& project_dir, bool verbose,
                         std::string& error, bool* created_out,
                         std::string* fingerprint_out) {
  namespace fs2 = std::filesystem;
  fs2::path dir = fs2::path(project_dir) / ".tie";
  std::error_code ec;
  fs2::create_directories(dir, ec);
  if (ec) {
    error = "无法创建 .tie 目录：" + dir.string();
    return false;
  }
  fs2::path keystore_path = dir / "debug.keystore";
  if (fs2::is_regular_file(keystore_path)) {
    // 既有文件须为 TIEKEY1 才能用：第 1 阶段打包组落盘前的回退路径
    // （keytool JKS / openssl PKCS#12）只作占位，build-apk 会以
    // PKG-423 拒收。调试密钥由 tiecc 管理、可再生：旧格式文件移至
    // debug.keystore.old（可恢复），重新生成 TIEKEY1（D-INT-12）。
    std::ifstream head(keystore_path, std::ios::binary);
    char magic[8] = {};
    bool is_tiekey1 = false;
    if (head) {
      head.read(magic, 8);
      is_tiekey1 = head.gcount() == 8 &&
                   std::string(magic, 8) == "TIEKEY1\n";
    }
    if (!is_tiekey1) {
      fs2::path old_path = dir / "debug.keystore.old";
      std::error_code ec2;
      fs2::remove(old_path, ec2);
      fs2::rename(keystore_path, old_path, ec2);
      if (ec2) {
        error = "旧格式调试密钥无法移出：" + keystore_path.string();
        return false;
      }
      if (verbose) {
        std::cout << "[tiecc] 旧格式调试密钥已移至 " << old_path.string()
                  << "，重新生成 TIEKEY1 调试密钥\n"
                  << std::flush;
      }
    } else {
      fs2::permissions(keystore_path,
                       fs2::perms::owner_read | fs2::perms::owner_write, ec);
      if (created_out != nullptr) *created_out = false;
      return true;
    }
  }
  if (!generateDebugKeystore(keystore_path, verbose, fingerprint_out)) {
    error = "无法生成调试密钥（TIEKEY1 格式；回退路径须本机有 keytool 或 openssl）";
    return false;
  }
  fs2::permissions(keystore_path,
                   fs2::perms::owner_read | fs2::perms::owner_write, ec);
  if (created_out != nullptr) *created_out = true;
  if (verbose) {
    std::cout << "[tiecc] 首次生成调试密钥：" << keystore_path.string() << "\n"
              << std::flush;
  }
  return true;
}

void printNewHelp() {
  std::cout
      << "用法：tiecc new <工程名> [--apk] [--permission-demo] "
         "[--language zh|en] "
         "[--path <目录>] [--no-git]\n"
      << "  <工程名>      必填；可含中文（包名按派生规则生成，label 保留原名）\n"
      << "  --apk         建 APK 工程（带 [android] 节与调试密钥生成）\n"
      << "  --permission-demo  权限演示模板（设计 §8.1 的骨架；含 --apk 的\n"
      << "                含义；无工程名时默认工程名 permission-demo）\n"
      << "  --language    工程默认语言；缺省 zh（第 1 阶段只支持 zh）\n"
      << "  --path <目录> 工程目录；缺省为当前目录下的 <工程名> 目录\n"
      << "  --no-git      不初始化 git 仓\n";
}

int runNew(const std::vector<std::string>& args) {
  std::string name;
  bool apk = false;
  bool permission_demo = false;
  bool no_git = false;
  std::string language = "zh";
  std::string path_arg;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a == "--help" || a == "-h") {
      printNewHelp();
      return 0;
    }
    if (a == "--apk") {
      apk = true;
    } else if (a == "--permission-demo") {
      permission_demo = true;
    } else if (a == "--no-git") {
      no_git = true;
    } else if (a == "--language") {
      if (i + 1 >= args.size()) {
        printCliError("CLI-001", "--language 缺参数值", "用法：--language zh|en");
        return 2;
      }
      language = args[++i];
    } else if (a == "--path") {
      if (i + 1 >= args.size()) {
        printCliError("CLI-001", "--path 缺参数值", "用法：--path <目录>");
        return 2;
      }
      path_arg = args[++i];
    } else if (a.rfind("--", 0) == 0) {
      Diagnostic d;
      d.code = "CLI-001";
      d.message = "未知参数 " + a;
      std::string sug = closestWord(
          a, {"--apk", "--permission-demo", "--language", "--path",
              "--no-git", "--help"});
      if (!sug.empty()) d.hint = "是否指 " + sug + "？";
      printDiagnostic(d, true);  // CLI-001 的“是否指”提示须默认可见（§7.1）
      return 2;
    } else if (name.empty()) {
      name = a;
    } else {
      printCliError("CLI-001", "new 只接受一个工程名",
                    "用法：tiecc new <工程名> [--apk]");
      return 2;
    }
  }
  // --permission-demo 含 --apk 的含义（演示程序只能是 APK 工程）；
  // 无工程名时默认 permission-demo（设计 §7.2 的字面形态）。
  if (permission_demo) apk = true;
  if (name.empty() && permission_demo) name = "permission-demo";
  if (name.empty()) {
    printCliError("CLI-001", "new 缺工程名", "用法：tiecc new <工程名> [--apk]");
    return 2;
  }
  // 工程名合法性（CLI-021）：空串、含 / 或 \、以 . 开头。
  if (name.find('/') != std::string::npos ||
      name.find('\\') != std::string::npos || name.front() == '.') {
    printCliError("CLI-021", "工程名非法：" + name,
                  "工程名不得含 / 或 \\，不得以 . 开头");
    return 2;
  }
  if (language == "en") {
    // §0.4 S-10：--language en 在语言模式判定入口报 TD-F-505（暂不支持
    // 类，前端域），不报 CLI-022。
    Diagnostic d;
    d.code = "TD-F-505";
    d.message = "暂不支持：英文模式（第 1 阶段只支持中文）";
    d.hint = "去掉 --language en，或改用 --language zh";
    printDiagnostic(d, false);
    return 1;
  }
  if (language != "zh") {
    printCliError("CLI-033", "--language 值非法：" + language,
                  "只接受 zh|en");
    return 2;
  }

  fs::path dir = path_arg.empty() ? fs::path(name) : fs::path(path_arg);
  std::error_code ec;
  bool existed = fs::exists(dir, ec);
  if (existed && !fs::is_empty(dir, ec)) {
    printCliError("CLI-022", "目录已存在且非空：" + dir.string(),
                  "换一个目录名，或先清空该目录");
    return 2;
  }
  bool created_dir = false;
  if (!existed) {
    if (!fs::create_directories(dir, ec) || ec) {
      printCliError("CLI-003", "无法创建工程目录：" + dir.string());
      return 2;
    }
    created_dir = true;
  }

  // 失败时清理：不产半成品工程（设计 §6.5：生成失败即 new 失败）。
  auto failCleanup = [&]() {
    if (created_dir) {
      std::error_code ec2;
      fs::remove_all(dir, ec2);
    }
  };

  std::string segment = derivePackageSegment(name);
  std::string package = derivePackageName(name, "com.example");
  std::string label = name;

  std::string proj = "[project]\nname = " + name + "\nlanguage = " + language +
                     "\nversion = 1.0\nversion_code = 1\n";
  if (apk) {
    proj += "\n[android]\npackage = " + package +
            "\npackage_prefix = com.example\nmin_sdk = 26\ntarget_sdk = 35\n"
            "label = " +
            label +
            "\nabi = arm64-v8a\n";
  }
  proj += "\n[files]\n\n[language]\ndefault = " + language + "\n";

  fs::create_directories(dir / "src", ec);
  std::string main_t = permission_demo
                           ? permissionDemoMainT(segment, package)
                           : greetingMainT(segment);
  if (!writeTextFile(dir / "tiedirect.proj", proj) ||
      !writeTextFile(dir / "src" / "main.t", main_t) ||
      !writeTextFile(dir / ".gitignore", "out/\n.tie/\n")) {
    printCliError("CLI-003", "无法写入工程文件（目录不可写）：" + dir.string());
    failCleanup();
    return 2;
  }

  if (apk) {
    std::string ks_error;
    bool created = false;
    std::string fingerprint;
    if (!ensureDebugKeystore(dir.string(), true, ks_error, &created,
                             &fingerprint)) {
      printCliError("PKG-423", ks_error, "检查磁盘写入权限后重试");
      failCleanup();
      return 1;
    }
    if (created && !fingerprint.empty()) {
      std::cout << "[new] 调试密钥指纹前 16 位：" << fingerprint << "\n";
    }
  }

  if (!no_git) {
    std::string git_cmd = "git init -q " + shellQuote(dir.string());
    if (runCommandQuiet(git_cmd) != 0) {
      std::cerr << "[new] 警告：git 不可用，未初始化 git 仓（继续）\n" << std::flush;
    }
  }

  std::cout << "工程路径：" << fs::absolute(dir, ec).string() << "\n"
            << "包名：" << package << "\n"
            << "label：" << label << "\n"
            << "下一步：cd " << dir.string() << " && tiecc build-apk\n"
            << std::flush;
  return 0;
}

}  // namespace tiedirect
