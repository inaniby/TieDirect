// cmd_verify_apk.h — tiecc verify-apk：盘上复核，与 build-apk 内存内自验
// 共用 verifyApkBytes（STAGE1-DESIGN.md §7.5、D 组 N22）。
//
// 定位注意：打包组 apk_verify.h 已落盘（V-S1–V-S5 内存内自验），但其
// 检查项形态（5 项 V-S）与 §7.5 的盘上复核（7 项：zip/v1/v2/v3/.so/
// Manifest/dex）不一致，且 verify_apk_file 只返回 bool、无逐项输出，
// 故本实现仍暂留 CLI 内（见偏差登记 D-CLI-3）。两边对齐（7 项 vs 5 项
// 的映射、逐项输出口）由协调员定后再迁移；函数签名与检查项清单在
// 移动时不变。另：RSA 公钥验签数学已有打包组 signer 的
// rsa_verify_pkcs1_sha256（D-CLI-7 可解），CLI 侧 v1/v2/v3 仍只做
// 摘要对照，验签接入待迁移时一并做。
//
// 检查项（D 草稿 §6.6）：ZIP 结构、v1+v2+v3 签名、.so 页对齐、AXML、
// hasCode/dex 一致性。RSA 公钥验签数学（大数模幂）在第 1 阶段 CLI 内
// 未实现——v1 的 .RSA 只做 DER 结构检查，v2/v3 只做 content digest
// 重算对照；RSA 验签由打包组 signer/apk_verify 补（偏差登记 D-CLI-7）。
// 跳过项在输出里明写 skip，不静默当作 ok。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

// SHA-256 薄适配（调 src/common/crypto.h；返回小写十六进制）。
// 供 cmd_new 回退路径共用；verifyApkBytes 内部直接调 crypto 的接口。
std::string tieccSha256(const uint8_t* data, size_t size);
std::vector<uint8_t> tieccSha256Bytes(const uint8_t* data, size_t size);

struct VerifyItem {
  std::string name;    // 检查项名，如 "zip 结构"
  std::string status;  // "ok" | "FAIL" | "skip"
  std::string detail;  // 一句话说明（skip 时写清跳过原因）
};

struct VerifyResult {
  bool passed = false;  // 全部非 skip 项 ok（skip 项不计入通过判定，但须明示）
  bool usage_error = false;  // 输入不是 ZIP（§7.8：用法错误，退出码 2）
  std::vector<VerifyItem> items;
};

// 对内存中的 APK 字节做全部检查（与内存内自验共用同一函数，不写两份）。
// verbose=true 时每项打印细节行（签名者证书指纹前 16 位、权限列表、.so 清单）。
VerifyResult verifyApkBytes(const std::vector<uint8_t>& bytes, bool verbose);

// verify-apk <apk 路径> [--verbose]
// 退出码（§7.8）：0 全部通过、1 任一项 FAIL、2 用法错误（文件缺失/不是
// ZIP）、3 内部错误。
int runVerifyApk(const std::vector<std::string>& args);
void printVerifyApkHelp();

}  // namespace tiedirect
