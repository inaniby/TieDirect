// cmd_verify_apk.cpp — tiecc verify-apk 薄 wrapper（W8，D-CLI-3）。
//
// 全部检查在 packaging/apk_verify.*（V-S1..V-S11）；本文件只读文件、
// 调 verify_apk_file_result()、按设计 §6.5 的映射打印 12 行。打印格式
// 与内迁前逐字节一致（每项一行 ok / FAIL / skip + 明细；--verbose 时
// 明细写进括号）；退出码规则不变（第 1 阶段 §7.8）。
#include "cmd_verify_apk.h"
#include "options.h"  // closestWord（CLI-001“是否指”提示）

#include <array>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

#include "common/crypto.h"  // sha256 / sha256_hex
#include "packaging/apk_verify.h"

namespace tiedirect {
namespace {

// One printed row: name + status + (verbose) detail.
struct PrintRow {
  std::string name;
  std::string status;  // "ok" | "FAIL" | "skip"
  std::string detail;
};

std::string ItemStatus(const VerifyItem& item) {
  if (item.skipped) return "skip";
  return item.first_passed ? "ok" : "FAIL";
}

}  // namespace

std::vector<uint8_t> tieccSha256Bytes(const uint8_t* data, size_t size) {
  std::array<uint8_t, 32> d = sha256(data, size);
  return std::vector<uint8_t>(d.begin(), d.end());
}

std::string tieccSha256(const uint8_t* data, size_t size) {
  return sha256_hex(data, size);
}

void printVerifyApkHelp() {
  std::cout << "用法：tiecc verify-apk <apk 路径> [--verbose]\n"
            << "  对磁盘上的 APK 做离线自验：ZIP 结构、签名 v1/v2/v3、.so 页对齐、\n"
            << "  .so 动态依赖（禁 libc.so.6 / GLIBC_*）、Manifest（AXML）、\n"
            << "  dex 与 hasCode 一致性、DEX 载体类、资源（res/ 与 R 类字段\n"
            << "  一一对应、最终 ID 无冲突）。只验 APK 自身完整性，\n"
            << "  不验应用逻辑、不跑应用、不连真机。未签名 APK 的 v1/v2/v3 三项\n"
            << "  记 skip（未签名），其余项正常检查。\n";
}

int runVerifyApk(const std::vector<std::string>& args) {
  std::string apk_path;
  bool verbose = false;
  for (size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (a == "--help" || a == "-h") {
      printVerifyApkHelp();
      return 0;
    } else if (a == "--verbose") {
      verbose = true;
    } else if (a.rfind("-", 0) == 0) {
      std::cerr << "tiecc: CLI-001: 未知参数 " << a << "\n";
      std::string sug = closestWord(a, {"--verbose", "--help"});
      if (!sug.empty()) {
        std::cerr << "  提示：是否指 " << sug << "？\n";  // §7.1：提示默认可见
      }
      std::cerr << std::flush;
      return 2;
    } else if (apk_path.empty()) {
      apk_path = a;
    } else {
      std::cerr << "tiecc: CLI-001: verify-apk 只接受一个 APK 路径\n"
                << std::flush;
      return 2;
    }
  }
  if (apk_path.empty()) {
    std::cerr << "tiecc: CLI-001: verify-apk 缺 APK 路径\n"
              << "  提示：用法见 tiecc verify-apk --help\n"
              << std::flush;
    return 2;
  }
  std::error_code ec;
  if (!std::filesystem::is_regular_file(apk_path, ec)) {
    std::cerr << "tiecc: CLI-001: APK 文件不存在：" << apk_path << "\n"
              << std::flush;
    return 2;
  }
  Diagnostics diags;
  VerifyResult result;
  try {
    result = verify_apk_file_result(apk_path, diags);
  } catch (...) {
    std::cerr << "tiecc: 内部错误：verify-apk 校验时抛异常\n"
              << "请报 bug，附复现文件：" << apk_path << "\n"
              << std::flush;
    return 3;
  }
  // Not a ZIP (or unreadable central directory): a single zip row,
  // like the pre-migration CLI. Exit 2 only for "not a ZIP".
  if (result.items.size() == 1) {
    const VerifyItem& item = result.items[0];
    std::cout << "[verify] zip 结构：" << ItemStatus(item);
    if (verbose && !item.detail.empty()) {
      std::cout << "（" << item.detail << "）";
    }
    std::cout << "\n";
    std::cout << "verify-apk: FAIL\n";
    return result.not_a_zip ? 2 : 1;
  }
  // 13 printed rows from the 11 V-S items (§6.5 mapping table).
  const VerifyItem* by_id[12] = {};
  for (const auto& item : result.items) {
    if (item.id.size() >= 4 && item.id[0] == 'V' && item.id[1] == '-' &&
        item.id[2] == 'S') {
      int n = 0;
      bool digits = true;
      for (size_t i = 3; i < item.id.size(); ++i) {
        if (item.id[i] < '0' || item.id[i] > '9') {
          digits = false;
          break;
        }
        n = n * 10 + (item.id[i] - '0');
      }
      if (digits && n >= 1 && n <= 11) by_id[n] = &item;
    }
  }
  bool complete = true;
  for (int n = 1; n <= 11; ++n)
    if (by_id[n] == nullptr) complete = false;
  if (!complete) {
    // Defensive fallback (should not happen): print raw items.
    for (const auto& item : result.items) {
      std::cout << "[verify] " << item.id << "：" << ItemStatus(item);
      if (verbose && !item.detail.empty()) {
        std::cout << "（" << item.detail << "）";
      }
      std::cout << "\n";
    }
    std::cout << "verify-apk: " << (result.ok ? "PASS" : "FAIL") << "\n";
    return result.ok ? 0 : 1;
  }
  std::vector<PrintRow> rows;
  auto row = [&](const std::string& name,
                 const VerifyItem* item) {
    PrintRow r;
    r.name = name;
    r.status = ItemStatus(*item);
    r.detail = item->detail;
    rows.push_back(std::move(r));
  };
  auto row2 = [&](const std::string& name,
                  const VerifyItem* item) {
    PrintRow r;
    r.name = name;
    if (item->second_skipped) {
      r.status = "skip";
    } else {
      r.status = item->second_passed ? "ok" : "FAIL";
    }
    r.detail = item->detail2;
    rows.push_back(std::move(r));
  };
  row("zip 结构", by_id[4]);
  row("v1 签名", by_id[1]);
  row("v2 签名", by_id[2]);
  row("v3 签名", by_id[3]);
  row2(".so 对齐", by_id[4]);
  row(".so 动态依赖", by_id[6]);
  row(".so 名字 ASCII", by_id[8]);
  row(".so 未定义符号", by_id[10]);
  row("Manifest", by_id[5]);
  row("dex 与 hasCode", by_id[7]);
  row2("DEX 载体类", by_id[7]);
  row("资源", by_id[9]);
  row("启动器图标", by_id[11]);  // D-INT-129: V-S11
  for (const auto& r : rows) {
    std::cout << "[verify] " << r.name << "：" << r.status;
    if (verbose && !r.detail.empty()) {
      std::cout << "（" << r.detail << "）";
    }
    std::cout << "\n";
  }
  std::cout << "verify-apk: " << (result.ok ? "PASS" : "FAIL") << "\n";
  if (result.not_a_zip) return 2;  // 不是 ZIP → 用法错误（§7.8）
  return result.ok ? 0 : 1;
}

}  // namespace tiedirect
