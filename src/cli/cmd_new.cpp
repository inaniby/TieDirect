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
         "        变量 已发起: 逻辑型 = 请求权限(\"android.permission.CAMERA\")\n"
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

// WebView + JS 桥演示骨架（第 3 段 W10；P3-8 (a)）。字段持有 WebView
// （stdlib/WebView.t 指代类），onCreate 覆写里建实例并 setContentView
// （W8 试探形态；创建完毕里的 #this.setContentView 不走——#this 的
// Java 调用只在生命周期覆写里决议），创建完毕里把字段先拷到 Java
// 局部再调四个方法——#字段 作 addJavascriptInterface 的接收者时，
// W6 的拦截路径把 #网页 当局部变量查（TD-I-102 无槽位），拷局部是
// W6 已知绕法（字段作实参同款）；桥对象须是普通标识符结绳局部变量，
// #桥对象不触发拦截。JS 默认是关的，须先
// `getSettings().setJavaScriptEnabled(true)`（分两句写——链式调用
// 中间返回值 sema 不回填），否则页内脚本不跑、V9 永不触发。加载的
// 是 data URL 自带页（不依赖网络）：页面
// 可见内容供 V8 截图，onload 脚本调 bridge.问候 供 V9（问候方法内
// 打“JS桥调用”行），再调未标注的 bridge.普通方法——DEX 里根本无
// 此方法，JS 侧抛异常被 catch，页面显示“普通方法不可达”（V9 负
// 向）。@code 字符串里不能用单引号（词法器当字符字面量）与 `+` 串
// 联（子集外），故页内字符串一律用 `\"` 转义双引号。INTERNET 权
// 限保留（@附加权限示例；data 页本身不走网络）。资源取值
// （R.string.app_name）只在 examples/webview-demo 里另加（须配
// deps/demo-res.aar，脚手架不写二进制文件）。
std::string webviewDemoMainT(const std::string& package_segment,
                             const std::string& package) {
  return "// tiedirect:language=zh\n"
         "包名 示例." +
         package_segment +
         "\n"
         "\n"
         "导入 结绳.安卓\n"
         "\n"
         "类 桥接\n"
         "    @JavascriptInterface\n"
         "    方法 问候(内容: 文本): 文本\n"
         "        文本.输出(\"JS桥调用 问候 \" + 内容)\n"
         "        返回 \"你好 \" + 内容\n"
         "    结束 方法\n"
         "\n"
         "    方法 普通方法(内容: 文本): 文本\n"
         "        返回 \"普通 \" + 内容\n"
         "    结束 方法\n"
         "结束 类\n"
         "\n"
         "@附加权限(\"android.permission.INTERNET\")\n"
         "类 网页演示 : 活动\n"
         "    变量 网页: WebView\n"
         "\n"
         "    方法 准备界面()\n"
         "        @code\n"
         "            protected void onCreate(android.os.Bundle savedInstanceState) {\n"
         "                super.onCreate(savedInstanceState);\n"
         "                #网页 = new android.webkit.WebView(#this);\n"
         "                #this.setContentView(#网页);\n"
         "            }\n"
         "        @end\n"
         "    结束 方法\n"
         "\n"
         "    事件 网页演示:创建完毕()\n"
         "        准备界面()\n"
         "        变量 桥对象: 桥接\n"
         "        @code\n"
         "            android.webkit.WebView wv = #网页;\n"
         "            wv.setWebViewClient(new " +
         package +
         ".TieDirectWebViewClient());\n"
         "            wv.setWebChromeClient(new " +
         package +
         ".TieDirectWebChromeClient());\n"
         "            android.webkit.WebSettings ws = wv.getSettings();\n"
         "            ws.setJavaScriptEnabled(true);\n"
         "            wv.addJavascriptInterface(桥对象, \"bridge\");\n"
         "            wv.loadUrl(\"data:text/html,<h1>你好TieDirect</h1><script>document.body.innerHTML=bridge.问候(\\\"世界\\\");try{bridge.普通方法(\\\"x\\\");document.body.innerHTML+=\\\"|普通方法可达\\\";}catch(e){document.body.innerHTML+=\\\"|普通方法不可达\\\";}</script>\");\n"
         "        @end\n"
         "    结束 事件\n"
         "\n"
         "    事件 网页演示:网页加载完毕(网址: 文本)\n"
         "        文本.输出(\"网页加载完毕 \" + 网址)\n"
         "    结束 事件\n"
         "\n"
         "    事件 网页演示:网页加载失败(网址: 文本, 错误码: 整数, 描述: 文本)\n"
         "        文本.输出(\"网页加载失败 \" + 网址)\n"
         "    结束 事件\n"
         "\n"
         "    事件 网页演示:网页加载进度(网址: 文本, 进度: 整数)\n"
         "        文本.输出(\"网页加载进度 \" + 网址)\n"
         "    结束 事件\n"
         "\n"
         "    事件 网页演示:网页脚本弹窗(网址: 文本, 消息: 文本): 逻辑型\n"
         "        文本.输出(\"网页脚本弹窗 \" + 网址)\n"
         "        返回 真\n"
         "    结束 事件\n"
         "结束 类\n";
}

// TTS 演示骨架（第 3 段 W10；P3-8 (a)）。字段持有 TextToSpeech
// （stdlib/TextToSpeech.t 指代类）；speak 用 new Bundle() 作第 3
// 参数——null 作 Bundle 实参在 #字段 接收者下会被当作局部变量名
// （TD-I-102），new Bundle() 避开（W10 试探 T1 形态）。
std::string ttsDemoMainT(const std::string& package_segment,
                         const std::string& package) {
  return "// tiedirect:language=zh\n"
         "包名 示例." +
         package_segment +
         "\n"
         "\n"
         "导入 结绳.安卓\n"
         "\n"
         // D-INT-72：Android 11+ 包可见性——无 <queries> 声明时
         // TextToSpeech 绑不上引擎、onInit 回 -1。
         "@附加能力(\"语音合成\")\n"
         "类 语音演示 : 活动\n"
         "    变量 语音: TextToSpeech\n"
         "\n"
         "    事件 语音演示:创建完毕()\n"
         "        @code\n"
         "            #语音 = new android.speech.tts.TextToSpeech(#this, new " +
         package +
         ".TieDirectTtsInitListener());\n"
         "            #语音.setOnUtteranceProgressListener(new " +
         package +
         ".TieDirectTtsProgressListener());\n"
         "        @end\n"
         "    结束 事件\n"
         "\n"
         "    事件 语音演示:语音合成就绪(状态: 整数)\n"
         "        文本.输出(\"语音合成就绪\")\n"
         "        @code\n"
         "            #语音.speak(\"你好\", 0, new android.os.Bundle(), \"u1\");\n"
         "        @end\n"
         "    结束 事件\n"
         "\n"
         "    事件 语音演示:语音朗读开始(话语编号: 文本)\n"
         "        文本.输出(\"语音朗读开始 \" + 话语编号)\n"
         "    结束 事件\n"
         "\n"
         "    事件 语音演示:语音朗读完成(话语编号: 文本)\n"
         "        文本.输出(\"语音朗读完成 \" + 话语编号)\n"
         "    结束 事件\n"
         "\n"
         "    事件 语音演示:语音朗读失败(话语编号: 文本)\n"
         "        文本.输出(\"语音朗读失败 \" + 话语编号)\n"
         "    结束 事件\n"
         "结束 类\n";
}

// 悬浮窗演示骨架（第 3 段 W10；P3-8 (a)；W10 试探 ov1 形态）。
// 全部 Java 语句集中在一个 @code 块里：TextView 用 append（setText
// 因 CharSequence 重载歧义解不出），setOnTouchListener / getContext
// 须把接收者强转为声明类（绑定表只查本类方法），WindowManager 用
// 字面量（静态字段访问 @code 不支持），用户须在系统设置里手动授予
// “在其他应用上层显示”才可见悬浮窗。
std::string overlayDemoMainT(const std::string& package_segment,
                             const std::string& package) {
  return "// tiedirect:language=zh\n"
         "包名 示例." +
         package_segment +
         "\n"
         "\n"
         "导入 结绳.安卓\n"
         "\n"
         "@附加权限(\"android.permission.SYSTEM_ALERT_WINDOW\")\n"
         "类 悬浮演示 : 活动\n"
         "    事件 悬浮演示:创建完毕()\n"
         "        @code\n"
         "            android.widget.TextView tv = new android.widget.TextView(#this);\n"
         "            tv.append(\"悬浮窗\");\n"
         "            ((android.view.View)tv).setOnTouchListener(new " +
         package +
         ".TieDirectOverlayListener());\n"
         "            android.content.Context ctx = ((android.view.View)tv).getContext();\n"
         "            android.view.WindowManager wm = (android.view.WindowManager)ctx.getSystemService(\"window\");\n"
         "            android.view.WindowManager$LayoutParams lp = new android.view.WindowManager$LayoutParams(-2, -2, 2038, 8, -3);\n"
         "            ((android.view.ViewManager)wm).addView(tv, lp);\n"
         "        @end\n"
         "    结束 事件\n"
         "\n"
         "    事件 悬浮演示:悬浮窗触摸(动作: 整数, x: 整数, y: 整数)\n"
         "        文本.输出(\"悬浮窗触摸\")\n"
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
         "[--webview-demo] [--tts-demo] [--overlay-demo] "
         "[--language zh|en] "
         "[--path <目录>] [--no-git]\n"
      << "  <工程名>      必填；可含中文（包名按派生规则生成，label 保留原名）\n"
      << "  --apk         建 APK 工程（带 [android] 节与调试密钥生成）\n"
      << "  --permission-demo  权限演示模板（设计 §8.1 的骨架；含 --apk 的\n"
      << "                含义；无工程名时默认工程名 permission-demo）\n"
      << "  --webview-demo  WebView + JS 桥演示模板（含 --apk 的含义；无工程名\n"
      << "                时默认工程名 webview-demo）\n"
      << "  --tts-demo    TTS 演示模板（含 --apk 的含义；无工程名时默认工程名\n"
      << "                tts-demo）\n"
      << "  --overlay-demo  悬浮窗演示模板（含 --apk 的含义；无工程名时默认\n"
      << "                工程名 overlay-demo）\n"
      << "  --language    工程默认语言；缺省 zh（第 1 阶段只支持 zh）\n"
      << "  --path <目录> 工程目录；缺省为当前目录下的 <工程名> 目录\n"
      << "  --no-git      不初始化 git 仓\n";
}

int runNew(const std::vector<std::string>& args) {
  std::string name;
  bool apk = false;
  bool permission_demo = false;
  bool webview_demo = false;
  bool tts_demo = false;
  bool overlay_demo = false;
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
    } else if (a == "--webview-demo") {
      webview_demo = true;
    } else if (a == "--tts-demo") {
      tts_demo = true;
    } else if (a == "--overlay-demo") {
      overlay_demo = true;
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
          a, {"--apk", "--permission-demo", "--webview-demo", "--tts-demo",
              "--overlay-demo", "--language", "--path", "--no-git",
              "--help"});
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
  // 演示模板含 --apk 的含义（演示程序只能是 APK 工程）；无工程名时
  // 默认工程名为模板名。一次只能选一个演示模板。
  int demo_count = (permission_demo ? 1 : 0) + (webview_demo ? 1 : 0) +
                   (tts_demo ? 1 : 0) + (overlay_demo ? 1 : 0);
  if (demo_count > 1) {
    printCliError("CLI-001", "只能选一个演示模板",
                  "在 --permission-demo/--webview-demo/--tts-demo/"
                  "--overlay-demo 中只选一个");
    return 2;
  }
  if (permission_demo || webview_demo || tts_demo || overlay_demo)
    apk = true;
  if (name.empty() && permission_demo) name = "permission-demo";
  if (name.empty() && webview_demo) name = "webview-demo";
  if (name.empty() && tts_demo) name = "tts-demo";
  if (name.empty() && overlay_demo) name = "overlay-demo";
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
  std::string main_t;
  if (permission_demo) {
    main_t = permissionDemoMainT(segment, package);
  } else if (webview_demo) {
    main_t = webviewDemoMainT(segment, package);
  } else if (tts_demo) {
    main_t = ttsDemoMainT(segment, package);
  } else if (overlay_demo) {
    main_t = overlayDemoMainT(segment, package);
  } else {
    main_t = greetingMainT(segment);
  }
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
