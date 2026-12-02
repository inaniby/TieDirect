// options.h — CLI 参数解析、工程配置（tiedirect.proj）解析、包名派生、
// --version 文案、诊断打印。只做参数与配置，不含任何编译逻辑。
#pragma once

#include <map>
#include <string>
#include <vector>

#include "driver.h"  // Diagnostics（src/common 落盘后走真头文件，否则走后备）

namespace tiedirect {

// 参数解析、工程配置加载、包名派生、版本文案、诊断打印。
// BuildOptions / ProjectConfig / TriState 的定义见 driver.h
//（driver.h 是底层头，options.h 包含它）。

// 读工程配置。成功返回 true；失败返回 false 并在 error 里写原因
//（不含错误码前缀，调用方按情形补 CLI-002 等码）。
bool loadProjectConfig(const std::string& project_dir, ProjectConfig& out,
                       std::string& error);

// 包名派生（STAGE1-DESIGN.md §7.2，沿用 Aster 的 aster new 规则）：
// 非 ASCII 字符变 '_'、段首须字母、数字开头补 'a'、无剩余用 app、
// 全包名上限 115 字节。label 保留工程原名（不在此函数处理）。
// 注意：设计 §7.2 的示例（我的应用 → wodeyingyong，拼音形态）与规则
// 正文（非 ASCII 变 '_'）不一致；本实现按规则正文，示例冲突见偏差登记。
std::string derivePackageSegment(const std::string& project_name);
std::string derivePackageName(const std::string& project_name,
                              const std::string& prefix);
bool isValidPackageName(const std::string& package);

// .so 基名派生（D-INT-40）：android.app.lib_name 与 .so 文件名必须
// 是 ASCII——Android 16 安装器会直接跳过非 ASCII 文件名的 .so 条目
// （真机 ls：应用目录下根本没有 lib/，.so 从未解压；D-INT-39 的
// CP437 误读解释已被证伪）。规则：包名最后一段；包名为空时用
// derivePackageSegment 对 fallback（工程名/--output-name）做 ASCII
// 清洗；最后一段本身含非 ASCII 时同样清洗。
std::string deriveAsciiSoName(const std::string& package_name,
                              const std::string& fallback);

// --version 文案：tiecc 0.0.1-dev (IR v1, <git 短哈希>)。
// IR 版本取 common/version.h 的 kIrVersion（与 ir/ir.h 同值）；哈希由构建期传入。
std::string tieccVersionString();

// 能力名校验：唯一表是 src/manifest/capabilities.def（manifest 组所有）；
// 此处只校验名字，未知能力名报 CLI-301（W8，D-CLI-4/S2-N28；旧码 CLI-011
// 只用于源码/清单侧的未知能力名，见 manifest_check/manifest_gen）。
bool isKnownCapability(const std::string& name);
std::string knownCapabilitiesList();  // 逗号分隔的已知能力名

// 诊断打印：错误行格式固定为 "文件:行:列: 错误码: 消息"
//（无位置的错误写 "tiecc: 错误码: 消息"）；--verbose 时每个错误后附
// "  提示：<hint>" 行。输出到 stderr。
void printDiagnostic(const Diagnostic& d, bool verbose);
void printFirstError(const Diagnostics& diags, bool verbose);
void printAllErrors(const Diagnostics& diags, bool verbose);

// 最近命令建议：未知命令/参数时给出“是否指 X？”提示。
std::string closestWord(const std::string& word,
                        const std::vector<std::string>& candidates);

// 小工具：逗号分隔拆分（去空白、去空项）；UTF-8 安全的 ASCII 小写化。
std::vector<std::string> splitCommaList(const std::string& s);
std::string asciiLower(const std::string& s);

}  // namespace tiedirect
