// cmd_new.h — tiecc new：建工程（--apk 时即生成调试密钥）。
#pragma once

#include <string>
#include <vector>

namespace tiedirect {

// new <工程名> [--apk] [--language zh|en] [--path <目录>] [--no-git]
// 返回退出码（§7.8：0 成功、1 构建类错误、2 用法错误）。
int runNew(const std::vector<std::string>& args);
void printNewHelp();

// 确保工程调试密钥存在（.tie/debug.keystore；不存在即生成，已存在则复用
// 并保证权限 0600）。成功返回 true；失败返回 false 并在 error 里写原因。
// created_out 非空时写是否本次新生成（供 new 打印指纹行）；
// fingerprint_out 非空且本次新生成时，写证书指纹前 16 位。
// 密钥格式为打包组 TIEKEY1（见 cmd_new.cpp），与 Packaging::build_apk
// 的加载口径一致。
bool ensureDebugKeystore(const std::string& project_dir, bool verbose,
                         std::string& error, bool* created_out = nullptr,
                         std::string* fingerprint_out = nullptr);

}  // namespace tiedirect
