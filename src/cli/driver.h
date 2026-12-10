// driver.h — Compilation 编排：按管线顺序驱动各段，拥有 Arena 与 Diagnostics，
// 是各段产物所有权的总持有者（STAGE1-DESIGN.md §1.2.12）。
//
// 放置说明：BuildOptions / ProjectConfig 定义在本文件（而非 options.h），
// 因为 options.h（参数解析）与 driver.h（编排）互相需要这些类型；
// driver.h 是底层头，options.h 包含它，cmd_* 包含 options.h。
#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

#if __has_include("../common/diagnostics.h") && __has_include("../common/arena.h")
#include "../common/diagnostics.h"
#include "../common/arena.h"
#define TIECC_HAVE_COMMON 1
// CLI 除冻结 API（report/has_errors/first_error/to_json）外，还用
// Diagnostics::items() 与 error_count()；已落盘的 common 均已提供。
// 注意：common 的 to_json() 返回 bare 数组；diagnose --json 的对象形态
// （{"first_error","errors","error_count"}，见 §7.5）由 cmd_diagnose.cpp
// 自行用 items() 拼，不直接打印 to_json()（偏差登记 D-CLI-8）。
#else
// src/common 未落盘时的后备（见 fallback_common.h）；落盘后自动切换为真头文件。
#include "fallback_common.h"
#endif

// 管线守卫：全部上游段头文件齐全时，才编译 driver.cpp 里按管线顺序调
// 各段的代码；任一段未落盘时，build/build-apk/diagnose 走 CLI-090
//（见 driver.cpp 的 missingPipelineStage），tiecc 其余命令照常可用。
// 头文件路径按 STAGE1-DESIGN.md §1.2 的冻结文件名。
// 集成期注：A2 路临时占位 src/sema/ast.h（与 common 冲突）已在集成期
// 删除，hir/ir 改指 parser/ast.h；守卫不再需要排除该文件（D-CLI-11
// 随之关闭）。
#if defined(TIECC_HAVE_COMMON) && __has_include("../lexer/lexer.h") && \
    __has_include("../parser/parser.h") && __has_include("../sema/sema.h") && \
    __has_include("../hir/hir_builder.h") && \
    __has_include("../ir/ir_builder.h") && \
    __has_include("../ir/ir_verify.h") && \
    __has_include("../backend-aarch64/aarch64_backend.h") && \
    __has_include("../binding/binding_table.h") && \
    __has_include("../manifest/manifest_gen.h") && \
    __has_include("../packaging/packaging.h") && \
    __has_include("../packaging/artifact.h")
#define TIECC_HAVE_PIPELINE 1
#endif

#if defined(TIECC_HAVE_PIPELINE)
// 链接接线缝（LNK-1）已冻结：LinkOptions 与 linkObjectsToSharedLibrary
// 的权威声明在 src/packaging/linker.h（与本文件旧有的副本逐字节一致，
// linker.h 头注亦有说明）；此处直接引用，不再自留副本。
#include "../packaging/linker.h"
#endif

namespace tiedirect {

// 三态开关：未显式指定时按命令取缺省值（build 与 build-apk 缺省不同）。
enum class TriState { Unset, On, Off };

struct BuildOptions {
  std::string project_dir = ".";  // --project，缺省当前目录
  std::string out_dir;            // --out，空 = <工程>/out
  std::string abi = "arm64-v8a";
  bool release = false;
  bool verbose = false;
  int jobs = 1;
  std::string language;  // 空 = 取工程配置；zh|en
  bool no_registry_sharing = false;
  TriState strip = TriState::Unset;
  TriState gc_sections = TriState::Unset;
  std::vector<std::string> gc_keep;      // --gc-keep，可重复，逗号分隔累加
  std::vector<std::string> capabilities;  // --capability，可重复，逗号分隔累加
  std::string keystore;
  std::string key_alias;
  std::string keystore_password_file;
  std::string keystore_password;  // 已解析的 release 口令（文件 > 环境变量 > 空）；永不由命令行明文传入
  std::string android_jar;  // --android-jar，显式平台 jar 路径；空 = 不加载
                            // 平台 jar（W9 集成，选项 B：问候程序不受影响）
  bool no_multidex = false;  // --no-multidex（W7）：超限仍报 TD-D-102/103
  std::string multidex_keep;  // --multidex-keep <文件>（W7）；空 = 无 keep 文件
  // D-INT-128（图标修法后续，2026-12-10）：默认 16384——.so/dex 的
  // ZIP 内偏移做 16K 对齐（zipalign -f 16384 口径；Android 15+
  // 要求 16K 页对齐的 APK。仍可用 --page-size 4096 显式降回）。
  int page_size = 16384;
  int min_sdk = -1;     // -1 = 取工程配置
  int target_sdk = -1;  // -1 = 取工程配置
  bool sign = true;     // --sign / --no-sign（--no-sign 只许 debug）
  std::string carrier;  // --carrier activity|native（D-INT-80）；空 = 默认 native
};

// 工程配置 tiedirect.proj（INI；见 STAGE1-DESIGN.md §7.7 与 DECISIONS.md
// 第 2 条：[project] / [android] / [files] / [language]）。
struct ProjectConfig {
  std::string name;
  std::string language = "zh";
  std::string version_name = "1.0";
  int version_code = 1;
  std::string package;
  std::string package_prefix = "com.example";
  std::string label;
  std::string abi = "arm64-v8a";
  int min_sdk = 26;
  int target_sdk = 35;
  // D-INT-121: 自定义启动器图标母版路径（相对工程目录；空 = 默认图）。
  std::string icon;
  bool has_android = false;
  bool has_dependencies_section = false;  // 出现即警告 CLI-041（本节被忽略）
  std::map<std::string, std::string> files;  // [files] 逐文件语言覆盖
  std::string config_path;                   // 配置文件实际路径
};

struct DriverOptions {
  ProjectConfig config;
  BuildOptions build;
  bool apk = false;                 // true = build-apk，false = build（控制台）
  std::string stdlib_dir;           // 标准库目录（stdlib/*.t）；空 = 自动探测
  std::vector<std::string> sources;  // 待编 .t/.d.t（绝对路径）
  std::string out_dir;              // 已解析的输出目录（绝对或相对路径）
  std::string output_name;          // 产物名（不含后缀）：工程名
};

// 构建小结字段（STAGE1-DESIGN.md §6.5：固定格式，--verbose 结尾输出）。
struct BuildSummary {
  std::string output_path;
  size_t apk_bytes = 0;
  size_t so_bytes = 0;
  size_t manifest_bytes = 0;
  size_t files_compiled = 0;
  size_t files_reused = 0;  // 第 1 阶段无增量缓存，恒为 0（字段先占位）
  size_t files_new = 0;
  double total_seconds = 0;
  double compile_seconds = 0;
  double link_seconds = 0;
  double package_seconds = 0;
  double sign_seconds = 0;  // 第 1 阶段签名在打包段内计时，此字段恒为 0
  bool self_check_passed = false;
  std::string sha256;
};

// 一次编译的总持有者：拥有 Arena、Diagnostics、各段产物。
class Compilation {
 public:
  explicit Compilation(DriverOptions options);
  Arena& arena() { return arena_; }
  Diagnostics& diagnostics() { return diags_; }
  const BuildSummary& summary() const { return summary_; }
  const DriverOptions& options() const { return options_; }

  // 控制台构建：产物 <out>/<工程名>。0 成功；非 0 时 diagnostics 已记
  // 首错与全部错误清单（与 run_build_apk 同一约定）。
  int run_build();
  // APK 端到端构建：产物 <out>/<工程名>.apk。0 成功；非 0 时 diagnostics
  // 已记首错与全部错误清单。
  int run_build_apk();
  // 诊断：只跑词法→解析→语义三段，只报首错（文件顺序 → 文件内位置顺序，
  // 首个错误即停）。有错返回 1，无错返回 0，不产任何产物。
  int run_diagnose(const std::vector<std::string>& files);

  // 标准库目录探测：TIECC_STDLIB 环境变量 > 可执行文件相对路径
  // (<exe>/../stdlib) > 当前目录 stdlib。找不到返回空串。
  static std::string findStdlibDir(const std::string& argv0);

 private:
  // build（apk=false）与 build-apk（apk=true）的公共管线；apk=false 时
  // 在链接后即写盘，不走 Manifest/打包段。
  int runPipeline(bool apk);

  DriverOptions options_;
  Arena arena_;
  Diagnostics diags_;
  BuildSummary summary_;
};  // class Compilation

}  // namespace tiedirect
