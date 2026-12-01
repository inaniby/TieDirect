// cmd_build.h — tiecc build / build-apk：端到端构建。
#pragma once

#include <string>
#include <vector>

namespace tiedirect {

// build / build-apk [--project <目录>] [--out <目录>] [--abi arm64-v8a]
//   [--release] [--verbose] [--jobs 1] [--language zh|en]
//   [--no-registry-sharing] [--strip|--no-strip]
//   [--gc-sections|--no-gc-sections] [--gc-keep <符号>[,...]]
//   [--capability <能力名> ...] [--keystore <路径> --key-alias <别名>]
//   [--keystore-password-file <文件>] [--page-size 4096|16384]
//   [--min-sdk N] [--target-sdk N] [--sign|--no-sign]
// apk=true 为 build-apk，false 为 build。返回退出码（§7.8）。
int runBuild(const std::vector<std::string>& args, bool apk);
void printBuildHelp(bool apk);

}  // namespace tiedirect
