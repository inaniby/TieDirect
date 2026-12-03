// cmd_verify_apk.h — tiecc verify-apk：盘上复核，薄 wrapper（W8，
// D-CLI-3/S2-N30）。全部检查在 packaging/apk_verify.*（V-S1..V-S10）；
// 本文件只做三件事：读文件、调 verify_apk_file_result()、按 12 项打印
// （映射表见设计 §6.5/§7.5：V-S4 拆 zip 结构 + .so 对齐，V-S7 拆
// dex 与 hasCode + DEX 载体类，V-S9 为资源行）。
//
// 跳过项在输出里明写 skip，不静默当作 ok。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

// SHA-256 薄适配（调 src/common/crypto.h；返回小写十六进制）。
// 供 cmd_new 回退路径共用。
std::string tieccSha256(const uint8_t* data, size_t size);
std::vector<uint8_t> tieccSha256Bytes(const uint8_t* data, size_t size);

// verify-apk <apk 路径> [--verbose]
// 退出码（§7.8）：0 全部通过、1 任一项 FAIL、2 用法错误（文件缺失/不是
// ZIP）、3 内部错误。
int runVerifyApk(const std::vector<std::string>& args);
void printVerifyApkHelp();

}  // namespace tiedirect
