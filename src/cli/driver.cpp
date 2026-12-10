// driver.cpp — Compilation 编排实现：按管线顺序驱动各段。
//
// 管线顺序（STAGE1-DESIGN.md §1.3）：
//   Lexer → Parser → Sema → HirBuilder → IrBuilder → verify_ir
//   → AArch64Backend → linker（接线缝 LNK-1，见 driver.h）
//   → ManifestGen → Packaging（内含自查 C1–C9 → ZIP → 签名 → 内存内自验）
// 入口约定与 B 路一致：后端生成 ANativeActivity_onCreate，调用首个类的
// 创建完毕 处理函数。文本.输出 决议为 CallBuiltin "td_print"（A2 路实现，
// CLI 只需透传 IR，不在此处特殊处理）。
//
// 任一段头文件未落盘时（TIECC_HAVE_PIPELINE 未定义），run_build /
// run_build_apk / run_diagnose 在 diagnostics 里记 CLI-090（临时码，
// 见偏差登记 D-CLI-2）并返回 1；其余命令不受影响。
#include "driver.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <sstream>

#include "common/carrier_kind.h"  // D-INT-80：CarrierKind
#include "common/crypto.h"  // sha256_hex（产物 SHA-256）
#include "options.h"

#if defined(TIECC_HAVE_PIPELINE)
#include "../backend-aarch64/aarch64_backend.h"
#include "../backend-dex/dex_backend.h"  // stage 2: carrier DEX emission
#include "../backend-dex/dex_debug.h"   // stage 2: line-map file
#include "../binding/android_jar.h"  // stage 2: platform jar (W9)
#include "../binding/binding_table.h"
#include "../binding/carrier_classes.h"  // stage 3 W10: 生成载体类注入
#include "../binding/dependency.h"  // stage 3 W8: DEP-1 依赖声明解析
#include "../binding/dt_validator.h"
#include "../binding/resource_pool.h"  // stage 3 W8: 资源池
#include "../hir/hir_builder.h"
#include "../ir/ir_builder.h"
#include "../ir/ir_verify.h"
#include "../lexer/lexer.h"
#include "../manifest/axml.h"  // stage 3 W8: AAR manifest 包名提取
#include "../manifest/manifest_check.h"  // D-INT-121 I-6: AAR 清单合并
#include "../manifest/manifest_gen.h"
#include "../packaging/arsc_writer.h"  // D-INT-121: resources.arsc
#include "../packaging/artifact.h"
#include "../packaging/diag_util.h"  // D-INT-121: MFT-352
#include "../packaging/icon_gen.h"  // D-INT-121: 默认图标
#include "../packaging/packaging.h"
#include "../parser/parser.h"
#include "../sema/ast_util.h"  // stage 3 W8: 注解参数文本提取
#include "../sema/language_mode.h"
#include "../sema/sema.h"
#endif

namespace tiedirect {
namespace {

namespace fs = std::filesystem;

#if defined(TIECC_HAVE_PIPELINE)
// 以下辅助函数只在真实管线编译时使用；管线关闭时不编译，避免 -Werror
// 的 unused-function。
bool readFileText(const std::string& path, std::string& out) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::ostringstream ss;
  ss << in.rdbuf();
  out = ss.str();
  return true;
}

bool writeFileBytes(const std::string& path, const std::vector<uint8_t>& data) {
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  if (!data.empty()) {
    out.write(reinterpret_cast<const char*>(data.data()),
              static_cast<std::streamsize>(data.size()));
  }
  return static_cast<bool>(out);
}

double secondsSince(std::chrono::steady_clock::time_point start) {
  return std::chrono::duration<double>(std::chrono::steady_clock::now() -
                                       start)
      .count();
}

// 第 4 阶段 C14：行号映射文件路径 <工程>/.tie/line-map.txt（不进 APK，
// 设计 §2.7/§5.6）；建 .tie 目录并返回完整路径。
std::string line_map_path_for(const std::string& project_dir) {
  std::string tie_dir = project_dir;
  if (!tie_dir.empty() && tie_dir.back() != '/') tie_dir += '/';
  tie_dir += ".tie";
  std::error_code ec;
  std::filesystem::create_directories(tie_dir, ec);
  return tie_dir + "/line-map.txt";
}

// 第 4 阶段 C14：--verbose 时打印状态机段首行（构建输出即查表，
// 段号 -> 源码行的反查不须另读文件）。
void print_coro_line_map(const std::vector<LineMapEntry>& entries) {
  for (const LineMapEntry& e : entries)
    if (e.source == "state_machine")
      std::cout << "coro: " << format_line_map_entry(e) << std::endl;
}
#endif  // defined(TIECC_HAVE_PIPELINE)

// 缺失的管线段（按 §9 依赖顺序 W1→W9 报告首个缺失者）。
const char* missingPipelineStage() {
#if !defined(TIECC_HAVE_COMMON)
  return "src/common（W1 公共基础设施：diagnostics.h / arena.h）";
#elif !__has_include("../lexer/lexer.h")
  return "src/lexer（W2 词法器）";
#elif !__has_include("../parser/parser.h")
  return "src/parser（W3 解析器）";
#elif !__has_include("../sema/sema.h")
  return "src/sema（W4 语义分析）";
#elif !__has_include("../hir/hir_builder.h")
  return "src/hir（W5 HIR）";
#elif !__has_include("../ir/ir_builder.h") || !__has_include("../ir/ir_verify.h")
  return "src/ir（W6 IR）";
#elif !__has_include("../backend-aarch64/aarch64_backend.h")
  return "src/backend-aarch64（W7 原生后端）";
#elif !__has_include("../binding/binding_table.h")
  return "src/binding（W8 绑定读取器）";
#elif !__has_include("../manifest/manifest_gen.h")
  return "src/manifest（W9 Manifest）";
#elif !__has_include("../packaging/packaging.h") || \
    !__has_include("../packaging/artifact.h")
  return "src/packaging（W9 打包）";
#else
  return "未知段";
#endif
}

[[maybe_unused]] Diagnostic cli090() {
  Diagnostic d;
  d.level = Diagnostic::Level::Error;
  d.code = "CLI-090";
  d.message = std::string("第 1 阶段管线模块尚未交付，build/build-apk/diagnose "
                          "暂不可用（缺：") +
              missingPipelineStage() + "）";
  d.hint = "等对应 lanes 落盘后重编 tiecc 即可；new/verify-apk/complete/--version 不受影响";
  return d;
}

}  // namespace


// 诊断/语言判定用的相对路径：工程目录下取相对工程目录的路径；
// 标准库目录下取 "stdlib/<文件名>"；其余取文件名。
std::string displayPath(const std::string& path,
                        const std::string& project_dir,
                        const std::string& stdlib_dir) {
  std::error_code ec;
  fs::path p = fs::weakly_canonical(path, ec);
  if (!project_dir.empty()) {
    fs::path proj = fs::weakly_canonical(project_dir, ec);
    fs::path rel = fs::relative(p, proj, ec);
    if (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
      return rel.generic_string();
  }
  if (!stdlib_dir.empty()) {
    fs::path lib = fs::weakly_canonical(stdlib_dir, ec);
    fs::path rel = fs::relative(p, lib, ec);
    if (!ec && !rel.empty() && rel.generic_string().rfind("..", 0) != 0)
      return "stdlib/" + rel.generic_string();
  }
  return p.filename().generic_string();
}

// 按 §2.6 判定单个文件的语言模式（CLI --language > 文件声明 >
// 工程逐文件 > 工程缺省 > zh）。importer 继承第 1 阶段未接线
// （D-INT-3）：全部文件按根文件判定。
std::optional<LanguageDecision> decideLanguageFor(
    const std::string& text, const std::string& rel,
    const DriverOptions& options, Diagnostics& diags) {
  LanguageInputs inputs;
  if (!options.build.language.empty())
    inputs.cli.language = options.build.language;
  inputs.project.default_language = options.config.language;
  auto it = options.config.files.find(rel);
  if (it != options.config.files.end())
    inputs.project.per_file[rel] = it->second;
  return decide_language(text, rel, inputs, diags);
}

Compilation::Compilation(DriverOptions options) : options_(std::move(options)) {}

std::string Compilation::findStdlibDir(const std::string& argv0) {
  if (const char* env = std::getenv("TIECC_STDLIB")) {
    if (env[0] != '\0' && fs::is_directory(env)) return env;
  }
  std::string exe_arg = argv0.empty() ? "/proc/self/exe" : argv0;
  std::error_code ec;
  fs::path exe = fs::canonical(exe_arg, ec);
  if (!ec) {
    fs::path cand = exe.parent_path().parent_path() / "stdlib";
    if (fs::is_directory(cand)) return cand.string();
    cand = exe.parent_path() / "stdlib";
    if (fs::is_directory(cand)) return cand.string();
  }
  if (fs::is_directory("stdlib")) return "stdlib";
  return "";
}

#if defined(TIECC_HAVE_PIPELINE)
// Stage 2 (W9 integration, DEP-1): the platform android.jar loads only
// when explicitly requested (--android-jar) or user deps are declared —
// option (B), so the greeting program never needs the jar.
// LoadBindingsWithPlatform itself always loads the jar (hard-fails
// BND-133 when missing), so the condition lives here, in the caller.
// Stage 3 W8: user deps come from ExtractDependencyDecls (parsed
// ClassDecl annotations); empty for the greeting program.
static BindingTable loadBindingsForPipeline(
    const BuildOptions& bo, const ProjectConfig& cfg,
    const std::vector<DependencyDecl>& deps, Diagnostics& diags) {
  BindingTable table;
  if (!bo.android_jar.empty()) {
    AndroidJarOptions jar_opts;
    jar_opts.explicit_path = bo.android_jar;
    jar_opts.min_sdk = static_cast<uint16_t>(cfg.min_sdk);
    table = LoadBindingsWithPlatform(deps, jar_opts, BindingOptions{}, diags);
  } else if (deps.empty()) {
    table = BindingTable::load({}, diags);
  } else {
    std::vector<std::string> paths;
    std::vector<bool> packaged;
    std::vector<std::vector<std::string>> exclusions;
    if (!ExpandDependencies(deps, &paths, &packaged, &exclusions, diags))
      return BindingTable();
    table = BindingTable::load_from_dependencies(paths, packaged, exclusions,
                                                 BindingOptions{}, diags);
  }
  // 第 3 段 W10：生成载体类（`TieDirectWebViewClient` 等）注入绑定表，
  // 用户侧 `new <包>.TieDirectXxx()` 才可决议（见 carrier_classes.h）。
  // 注入失败即记诊断、调用方按 has_errors 中止；包名为空（非 APK
  // 工程）时不注入。
  if (!diags.has_errors() &&
      !AddGeneratedCarrierClasses(&table, cfg.package, diags))
    return BindingTable();
  return table;
}

// DEP-1 最小接线（第 3 段 W8）：从已解析 AST 的类注解里提取
// @外部依赖库 声明。注解只认类级（解析器只支持挂在声明上；文件级
// 注解须挂在任一类上）。参数文本按 ParseDependencyDecl 要求的形态
// 重建（字符串重加引号并转义；布尔取 真/假；其它形态原样交
// ParseDependencyDecl 报 BND-140）。
bool ExtractDependencyDecls(const std::vector<SemaFile>& files,
                            const std::string& project_dir,
                            Diagnostics& diags,
                            std::vector<DependencyDecl>* out) {
  for (const SemaFile& f : files) {
    if (f.unit == nullptr) continue;
    std::string base_dir = project_dir;
    size_t slash = f.file_path.find_last_of('/');
    if (slash != std::string::npos) base_dir = f.file_path.substr(0, slash);
    for (const ClassDecl* cls : f.unit->classes) {
      if (cls == nullptr) continue;
      for (const Annotation* ann : cls->annotations) {
        if (ann == nullptr || ann->name != "外部依赖库") continue;
        std::string text = "@外部依赖库(";
        bool first = true;
        for (const AnnotationArg& arg : ann->args) {
          if (!first) text += ", ";
          first = false;
          if (!arg.name.empty()) {
            text += arg.name;
            text += "=";
          }
          if (const auto* s =
                  dynamic_cast<const StringLiteral*>(arg.value)) {
            text += '"';
            for (char c : s->value) {
              if (c == '"' || c == '\\') text += '\\';
              text += c;
            }
            text += '"';
          } else {
            text += annotation_arg_text(arg.value);
          }
        }
        text += ")";
        DependencyDecl decl;
        if (!ParseDependencyDecl(text, base_dir, f.file_path,
                                 ann->range.begin.line, &decl, diags))
          return false;  // BND-140 已记
        out->push_back(std::move(decl));
      }
    }
  }
  return true;
}

// W8 资源池接线：无 AAR 且无应用图标时空过；否则从各 AAR manifest 提取包名
// （read_axml；失败或非 ASCII 则留空，由建池兜底为
// tiedirect.res.lib<N>），建合并池（1:1 检查 PKG-451 在内），
// 挂到绑定表供 sema/两后端/打包共用。--verbose 打印每库重编号行。
// D-INT-121：app_icon_files 是应用自带资源（默认图标经 I-2 生成器；
// 自定义母版经 I-5 的 GenerateCustomIcon，由调用方在 cfg.icon 非空
// 时算出）。AddAppResource 须在 Build 之前调，
// 池播种时应用资源排首位、优先于库（mipmap/ic_launcher → 0x7f010000）。
bool AttachResourcePool(BindingTable* bindings, bool verbose,
                        Diagnostics& diags,
                        const std::vector<ResFileEntry>& app_icon_files = {}) {
  if (bindings->aar_resources.empty() && app_icon_files.empty())
    return true;
  std::vector<AarResources> libs = bindings->aar_resources;
  for (size_t i = 0; i < libs.size(); ++i) {
    if (libs[i].manifest_bytes.empty()) continue;
    Diagnostics tmp;
    AxmlElement root;
    if (!read_axml(libs[i].manifest_bytes, &root, tmp)) continue;
    std::string pkg = root.attr_value("", "package");
    bool ascii = !pkg.empty();
    for (char c : pkg)
      if (static_cast<unsigned char>(c) > 0x7f) ascii = false;
    if (ascii) libs[i].package = pkg;
  }
  auto pool = std::make_shared<ResourcePool>();
  if (!app_icon_files.empty())
    pool->AddAppResource("mipmap", "ic_launcher", app_icon_files);
  if (!pool->Build(libs, diags)) return false;  // PKG-451 已记
  if (verbose) {
    for (const LibraryResourceSummary& s : pool->summaries()) {
      std::string base = s.aar_path;
      size_t slash = base.find_last_of('/');
      if (slash != std::string::npos) base = base.substr(slash + 1);
      std::cout << "resource: " << base << " R.txt rows=" << s.rtxt_rows
                << " ids=";
      if (s.min_final_id == 0 && s.max_final_id == 0) {
        std::cout << "none";
      } else {
        std::cout << "0x" << std::hex << std::setw(8) << std::setfill('0')
                  << s.min_final_id << "-0x" << std::setw(8)
                  << s.max_final_id << std::dec << std::setfill(' ');
      }
      std::cout << " res files=" << s.res_files << std::endl;
    }
  }
  bindings->set_resource_pool(std::move(pool));
  return true;
}
#endif

int Compilation::run_diagnose(const std::vector<std::string>& files) {
#if !defined(TIECC_HAVE_PIPELINE)
  (void)files;
  diags_.report(cli090());
  return 1;
#else
  // 依赖提取（DEP-1，第 3 段 W8）：先解析全部文件，再从类注解提
  // @外部依赖库 声明，绑定表建好后供 Sema 查询。
  std::vector<SemaFile> sema_files;
  uint32_t file_id = 0;  // 0-based（D-21；verify_ir 检查 7 要求 file_id < files.size()）
  for (const auto& path : files) {
    std::string text;
    if (!readFileText(path, text)) {
      Diagnostic d;
      d.level = Diagnostic::Level::Error;
      d.code = "CLI-001";
      d.file_path = path;
      d.message = "无法读取文件";
      diags_.report(d);
      return 1;
    }
    std::string rel = displayPath(path, options_.build.project_dir,
                                options_.stdlib_dir);
    auto decision = decideLanguageFor(text, rel, options_, diags_);
    if (!decision.has_value()) return 1;
    diags_.set_file_path(file_id, path);
    Lexer lexer(text, file_id, diags_);
    std::vector<Token> tokens = lexer.tokenize();
    if (diags_.has_errors()) return 1;  // 首错即停，不再继续检查后续文件
    Parser parser(std::move(tokens), arena_, diags_);
    AstCompilationUnit* ast = parser.parse();
    if (ast == nullptr || diags_.has_errors()) return 1;
    sema_files.push_back(SemaFile{ast, path});
    ++file_id;
  }
  std::vector<DependencyDecl> deps;
  if (!ExtractDependencyDecls(sema_files, options_.build.project_dir,
                              diags_, &deps))
    return 1;
  BindingTable bindings = loadBindingsForPipeline(
      options_.build, options_.config, deps, diags_);
  if (diags_.has_errors()) return 1;
  if (!AttachResourcePool(&bindings, options_.build.verbose, diags_))
    return 1;
  // 集成期模型：全部文件共享一个 Sema（跨文件符号：主窗口: 活动
  // 跨 TU 解析；设计 §1.2.4 的多文件构造器，见偏差登记 D-INT-1）。
  Sema sema(sema_files, arena_, bindings, diags_);
  if (!sema.run() || diags_.has_errors()) return 1;
  return 0;
#endif
}

int Compilation::run_build() { return runPipeline(false); }

int Compilation::run_build_apk() { return runPipeline(true); }

int Compilation::runPipeline(bool apk) {
#if !defined(TIECC_HAVE_PIPELINE)
  (void)apk;
  diags_.report(cli090());
  return 1;
#else
  auto start = std::chrono::steady_clock::now();
  const BuildOptions& bo = options_.build;
  const ProjectConfig& cfg = options_.config;

  // D-INT-80：载体种类（--carrier activity|native，空 = 默认 native）。
  // validateBuildArgs 已校验合法性；此处再解析一次（防御性 fail-closed，
  // 理论上到不了错误分支）。
  CarrierKind carrier_kind = CarrierKind::kNative;
  if (!bo.carrier.empty() &&
      !carrier_kind_from_string(bo.carrier, &carrier_kind)) {
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = "CLI-001";
    d.message = "--carrier 值非法：" + bo.carrier;
    d.hint = "只接受 activity|native";
    diags_.report(d);
    return 1;
  }

  // ---- 前端：全部 .t 文件先词法→解析，再共享一个 Sema（D-INT-1） ----
  // .d.t 只校验不进 IR（校验须等绑定表建好，见下）。
  auto compile_start = std::chrono::steady_clock::now();
  std::vector<SemaFile> sema_files;
  std::vector<std::string> dt_files;
  uint32_t file_id = 0;  // 0-based（D-21）
  size_t files_new = 0;
  for (const auto& path : options_.sources) {
    if (path.size() >= 4 && path.compare(path.size() - 4, 4, ".d.t") == 0) {
      dt_files.push_back(path);
      continue;
    }
    std::string text;
    if (!readFileText(path, text)) {
      Diagnostic d;
      d.level = Diagnostic::Level::Error;
      d.code = "CLI-001";
      d.file_path = path;
      d.message = "无法读取源文件";
      diags_.report(d);
      return 1;
    }
    std::string rel = displayPath(path, options_.build.project_dir,
                                options_.stdlib_dir);
    auto decision = decideLanguageFor(text, rel, options_, diags_);
    if (!decision.has_value()) return 1;
    diags_.set_file_path(file_id, path);
    Lexer lexer(text, file_id, diags_);
    std::vector<Token> tokens = lexer.tokenize();
    if (diags_.has_errors()) return 1;
    Parser parser(std::move(tokens), arena_, diags_);
    AstCompilationUnit* ast = parser.parse();
    if (ast == nullptr || diags_.has_errors()) return 1;
    sema_files.push_back(SemaFile{ast, path});
    ++file_id;
    ++files_new;
  }

  // ---- 绑定表（DEP-1，第 3 段 W8：依赖声明取自已解析 AST 的类注解）
  // + 资源池（W8：合并 R 表 + 1:1 检查 + 重编号，挂到绑定表） ----
  std::vector<DependencyDecl> deps;
  if (!ExtractDependencyDecls(sema_files, bo.project_dir, diags_, &deps))
    return 1;
  BindingTable bindings = loadBindingsForPipeline(bo, cfg, deps, diags_);
  if (diags_.has_errors()) return 1;
  // D-INT-121：图标进池，供清单引用发射（generate_manifest_axml）
  // 与 arsc writer 共用。cfg.icon 非空时用自定义母版（I-5），
  // 否则默认图（I-2）；母版非法记 MFT-352，不出包。
  std::vector<IconFile> icon_files;
  if (!cfg.icon.empty()) {
    std::string icon_path = (fs::path(bo.project_dir) / cfg.icon).string();
    std::ifstream in(icon_path, std::ios::binary);
    if (!in) {
      packaging_detail::ReportError(
          diags_, "MFT-352",
          "自定义图标母版读不到: " + cfg.icon + "（相对工程目录）");
      return 1;
    }
    std::vector<uint8_t> master((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
    icon_files = GenerateCustomIcon(master, diags_);
    if (icon_files.empty()) return 1;  // MFT-352 已记
  } else {
    icon_files = GenerateDefaultIcon();
  }
  std::vector<ResFileEntry> app_icon_files;
  for (const IconFile& f : icon_files)
    app_icon_files.push_back(ResFileEntry{f.path, f.png});
  if (!AttachResourcePool(&bindings, bo.verbose, diags_, app_icon_files))
    return 1;
  for (const std::string& dt : dt_files) {
    if (!validate_dt_file(dt, bindings, diags_)) return 1;
  }

  // ---- 语义：一个 Sema 跑全部 TU；Manifest 取共享 Sema 的声明 ----
  Sema sema(sema_files, arena_, bindings, diags_);
  // D-INT-95：--release 即正式版构建（调试版=false、正式版=true）；
  // 默认 debug 构建（调试版=true）。此前 set_debug_build 从未被调，
  // 两定义恒为默认值，--release 只影响签名——此处接通才名副其实。
  sema.set_debug_build(!bo.release);
  if (!sema.run() || diags_.has_errors()) return 1;
  ManifestDecl manifest_decl = sema.manifest_decl();

  // Stage 3 (W9, §7.3): statically-declared receivers (from @附加清单
  // fragments / raw_nodes) need TieDirectReceiver in the DEX even when
  // the source never subscribes #获得广播 — collect them before DEX
  // emission (manifest_decl.package_name is filled below from
  // cfg.package, so pass the config package explicitly).
  std::vector<StaticReceiverInfo> static_receivers =
      collect_static_receivers(manifest_decl, cfg.package);

  // ---- HIR → IR → verify → 后端：整个程序一个模块（D-INT-1） ----
  HirBuilder hir(sema_files, sema.symbol_table_mut(),
                 sema.generic_instantiations(), bindings, diags_, cfg.name);
  std::unique_ptr<HirModule> hir_module = hir.build();
  if (hir_module == nullptr || diags_.has_errors()) return 1;
  IrBuilder ir_builder(hir_module.get(), diags_);
  std::unique_ptr<IrModule> ir_module = ir_builder.build();
  if (ir_module == nullptr || diags_.has_errors()) return 1;
  if (!verify_ir(*ir_module, diags_, &bindings)) return 1;  // 不过即不交付后端
  // 第 4 阶段 C14：状态机行号映射（设计稿 §6.7）。控制台构建（!apk）
  // 在此即写 <工程>/.tie/line-map.txt——写在链接之前，缺 main 的
  // Android 模板工程（链接报 PKG-431）也能拿到映射文件；APK 构建在
  // DEX 段与载体条目合并后一次写出（见下 has_dex 块），此处只记不写。
  std::vector<LineMapEntry> sm_line_map =
      state_machine_line_map(*ir_module);
  if (!apk && !sm_line_map.empty()) {
    std::string line_map_path = line_map_path_for(bo.project_dir);
    if (!write_line_map(line_map_path, sm_line_map, diags_)) return 1;
    if (bo.verbose) {
      std::cout << "line map " << line_map_path << std::endl;
      print_coro_line_map(sm_line_map);
    }
  }
  AArch64Backend backend(*ir_module, &bindings, diags_);
  // Stage 2 (W3): Java_* forwarder symbols need the APK package.
  // Single source is the project config cfg.package — the same value
  // assigned to manifest_decl.package_name below (IrModule.module_name
  // is the first file's package and may fork from it; never use it).
  backend.set_app_package(cfg.package);
  backend.set_carrier_kind(carrier_kind);  // D-INT-80
  ObjectFile obj = backend.emit_object();
  if (diags_.has_errors()) return 1;
  std::vector<std::vector<uint8_t>> objects;
  objects.push_back(std::move(obj.bytes));
  summary_.compile_seconds = secondsSince(compile_start);
  summary_.files_compiled = files_new;
  summary_.files_new = files_new;
  summary_.files_reused = 0;  // 第 1 阶段无增量缓存

  // ---- 链接（接线缝 LNK-1：见 driver.h） ----
  auto link_start = std::chrono::steady_clock::now();
  LinkOptions link_opts;
  link_opts.shared_library = apk;
  link_opts.strip = bo.strip == TriState::On;
  link_opts.gc_sections = bo.gc_sections == TriState::On;
  link_opts.gc_keep = bo.gc_keep;
  // Stage 2 (W3): keep the Java_* forwarder sections under
  // --gc-sections, or the APK link drops them (no Java caller keeps
  // them alive from the linker's point of view).
  for (const std::string& sym : obj.exported_symbols) {
    if (sym.rfind("Java_", 0) == 0) link_opts.gc_keep.push_back(sym);
  }
  // D-INT-80: the link GC root follows the carrier. Activity mode
  // has no ANativeActivity_onCreate in the object; the root is the
  // JNI entry the generated onCreate calls (it is also in
  // obj.exported_symbols, hence in gc_keep above — this only moves
  // the -u root and the post-link check to the same symbol).
  if (carrier_kind == CarrierKind::kActivity)
    link_opts.entry_symbol = activity_carrier_entry_symbol(cfg.package);
  link_opts.abi = bo.abi;
  // L-7: minSdk stays in the frozen LinkOptions, but the link no
  // longer picks an NDK clang wrapper by it — the self-linker links
  // the APK .so, and one prebuilt td_runtime.o covers API 21–35
  // (L-0 ⑦). minSdk still reaches the manifest from manifest_decl.
  link_opts.min_sdk = manifest_decl.min_sdk;
  std::vector<uint8_t> linked =
      linkObjectsToSharedLibrary(objects, link_opts, diags_);
  if (linked.empty() || diags_.has_errors()) return 1;
  summary_.link_seconds = secondsSince(link_start);
  summary_.so_bytes = linked.size();

  // ---- 控制台形态：链接产物即为可执行文件，不走 Manifest/打包段 ----
  std::string out_name = options_.output_name.empty() ? cfg.name
                                                      : options_.output_name;
  std::string out_path = options_.out_dir;
  if (!out_path.empty() && out_path.back() != '/') out_path += '/';
  out_path += out_name;
  if (!apk) {
    if (!writeFileBytes(out_path, linked)) {
      Diagnostic d;
      d.level = Diagnostic::Level::Error;
      d.code = "CLI-003";
      d.message = "无法写入产物 " + out_path;
      diags_.report(d);
      return 1;
    }
    summary_.output_path = out_path;
    summary_.sha256 = sha256_hex(linked.data(), linked.size());
    summary_.total_seconds = secondsSince(start);
    return 0;
  }

  // ---- DEX（第 2 段 W1/W2）：载体类 → classes.dex；无载体类时为空，
  // 不产 DEX、不改 hasCode。包名唯一来源是工程配置 cfg.package。
  // W7 multidex（设计 §5）：超限时分包为 classes.dex +
  // classes2.dex……；--no-multidex 时仍报 TD-D-102/103。
  DexBackend dex_backend(*ir_module, &bindings, diags_);
  dex_backend.set_package(cfg.package);
  dex_backend.set_static_receiver(!static_receivers.empty());
  dex_backend.set_carrier_kind(carrier_kind);  // D-INT-80
  // D-INT-80：.so 名（Activity 模式下生成的 onCreate 用它调
  // System.loadLibrary；与清单 lib_name 的值相同）。
  dex_backend.set_so_name(deriveAsciiSoName(cfg.package, out_name));
  // D-INT-95：debug 构建（默认 true）；--release 即正式版构建，
  // 不生成 debug 标识。
  dex_backend.set_debug_build(!bo.release);
  {
    MultidexOptions mdx;
    mdx.no_multidex = bo.no_multidex;
    if (!bo.multidex_keep.empty()) {
      if (!parse_multidex_keep_file(bo.multidex_keep, &mdx.keep_classes,
                                    diags_))
        return 1;  // CLI-303（文件不存在 / 语法超出子集）
    }
    dex_backend.set_multidex_options(mdx);
    std::string cache_dir = bo.project_dir;
    if (!cache_dir.empty() && cache_dir.back() != '/') cache_dir += '/';
    cache_dir += ".tie/dex-cache";
    dex_backend.set_cache_dir(cache_dir);
  }
  std::vector<DexFile> dexes = dex_backend.emit_dexes();
  if (diags_.has_errors()) return 1;
  if (bo.verbose) {
    if (dexes.empty()) {
      std::cout << "dex: none" << std::endl;
    } else {
      const DexPartition& part = dex_backend.partition();
      for (size_t i = 0; i < dexes.size(); ++i) {
        std::cout << "dex[" << (i + 1) << "]: methods="
                  << dexes[i].method_ref_count << "/65536 fields="
                  << dexes[i].field_ref_count << "/65536 classes="
                  << (i < part.stats.size() ? part.stats[i].class_count : 0)
                  << std::endl;
      }
      if (dexes.size() > 1) {
        std::cout << "multidex: " << dexes.size() << " dex files; main dex classes:";
        for (const std::string& c : part.main_dex_classes)
          std::cout << " " << c;
        std::cout << std::endl;
      }
      const DexCacheStats& cs = dex_backend.cache_stats();
      if (cs.total > 0) {
        std::cout << "dex-cache: hit=" << cs.hits << "/total=" << cs.total
                  << std::endl;
      }
    }
  }
  bool has_dex = !dexes.empty();
  // D-INT-80: the Activity carrier needs a DEX carrier class
  // (TieDirectActivity extends android/app/Activity); a project with
  // no DEX has no carrier class, and its main activity would still be
  // android.app.NativeActivity — which reads the .so name from
  // android.app.lib_name that Activity mode does not write. Fail fast
  // instead of producing an APK that can never load its .so. (The
  // CLI suite's greeting project is such a no-DEX project; it must
  // stay on --carrier native.)
  if (carrier_kind == CarrierKind::kActivity && !has_dex) {
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = "CLI-305";
    d.message = "--carrier activity 需要 DEX 载体类：工程无 @code 内容、"
                "不发 DEX；无 DEX 的工程请用 --carrier native";
    diags_.report(d);
    return 1;
  }
  // 第 4 阶段 C14：行号映射写 <工程>/.tie/line-map.txt，不进 APK
  // （设计 §2.7）；载体条目（有 DEX 时）与状态机条目合并一次写出。
  // 无 DEX 但有状态机时仍写（只有状态机条目）。
  std::vector<LineMapEntry> line_map_entries = sm_line_map;
  if (has_dex) {
    std::vector<LineMapEntry> carrier_entries =
        carrier_line_map(*ir_module, dex_backend.carriers());
    line_map_entries.insert(line_map_entries.end(), carrier_entries.begin(),
                            carrier_entries.end());
  }
  if (!line_map_entries.empty()) {
    std::string line_map_path = line_map_path_for(bo.project_dir);
    if (!write_line_map(line_map_path, line_map_entries, diags_)) {
      return 1;
    }
    if (bo.verbose) {
      std::cout << (has_dex ? "dex: line map " : "line map ")
                << line_map_path << std::endl;
      print_coro_line_map(line_map_entries);
    }
  }

  // ---- Manifest（能力进声明表第 2 层；MFT-1 已核实：ManifestDecl 含
  // capabilities 字段，D 草稿为准。包名/label/.so 名/版本由 driver 按
  // 工程配置填——manifest_decl.h 注明 so_name 须由 driver 显式设置） ----
  manifest_decl.min_sdk = cfg.min_sdk;
  manifest_decl.target_sdk = cfg.target_sdk;
  // D-INT-72: CLI --capability 与源码 @附加能力 合并（去重），不得
  // 覆盖。旧写法 `manifest_decl.capabilities = bo.capabilities` 把
  // sema 已收集的源码能力（@附加能力("语音合成")）整个丢掉，清单
  // 缺 <queries>，Android 11+ 上 TextToSpeech 绑不上引擎、onInit 回
  // -1。CLI 未传 --capability 时 bo.capabilities 为空，旧写法等于
  // 清空源码能力。
  for (const std::string& cap : bo.capabilities)
    if (!manifest_decl.has_capability(cap))
      manifest_decl.capabilities.push_back(cap);
  manifest_decl.package_name = cfg.package;
  manifest_decl.has_code = has_dex;  // C9: 与 DEX 存在性一致
  // Stage 2 (W7 integration): carrier classes for manifest self-check
  // C4 (each must appear in DEX class_defs) and C5 (components may
  // point at carrier classes). Binary names come from the same
  // CarrierSet the DEX was built from, so the two cannot diverge.
  for (const CarrierClass& c : dex_backend.carriers().classes)
    manifest_decl.carrier_classes.push_back(c.binary_name);
  manifest_decl.label = cfg.label;
  // D-INT-40：.so 基名不用工程名（中文工程名会让 .so 文件名与
  // lib_name 含非 ASCII，Android 16 安装器直接跳过该条目、.so 从不
  // 落盘），改用包名最后一段（ASCII 清洗兜底）；清单 label 仍是中文。
  manifest_decl.so_name = deriveAsciiSoName(cfg.package, out_name);
  manifest_decl.carrier_kind = carrier_kind;  // D-INT-80
  manifest_decl.version_name = cfg.version_name;
  manifest_decl.version_code = cfg.version_code;
  // D-INT-121 (I-6, DEP-1 接线)：AAR 清单全量合并（sema 之后、清单
  // 生成之前；设计 §8）。合并只搬运引用描述串，ID 解析统一在发射
  // 时做。proj 图标（cfg.icon）优先：先显式记为 decl.icon，AAR 不
  // 覆盖（merge 的 decl->icon.empty() 守卫）；不打包的依赖不采纳，
  // 声明了 icon 时记 --verbose 一行并跳过（§8.3）。
  if (!cfg.icon.empty()) manifest_decl.icon = "@mipmap/ic_launcher";
  {
    std::vector<AarManifestInfo> aar_manifests;
    for (const AarResources& lib : bindings.aar_resources) {
      if (lib.manifest_bytes.empty()) continue;
      AarManifestInfo info;
      if (!parse_aar_manifest(lib.manifest_bytes, lib.aar_path, &info,
                              diags_))
        return 1;  // MFT-312 已记
      if (!lib.packaged) {
        if (bo.verbose && !info.app_icon.empty()) {
          std::cout << "manifest: skipped unpackaged AAR icon "
                    << info.app_icon << " from " << lib.aar_path
                    << std::endl;
        }
        continue;
      }
      aar_manifests.push_back(std::move(info));
    }
    if (!aar_manifests.empty())
      merge_aar_manifests(&manifest_decl, aar_manifests, diags_);
    if (diags_.has_errors()) return 1;
  }
  std::vector<uint8_t> manifest_axml =
      generate_manifest_axml(manifest_decl, bindings, diags_);
  if (diags_.has_errors()) return 1;
  summary_.manifest_bytes = manifest_axml.size();
  // Stage 3 (W9, §7.3): one --verbose line per static receiver
  // (collected before DEX emission; generation has now accepted them,
  // so exported/actions are the validated values). A static receiver
  // and a dynamic registration for the same action both receive the
  // broadcast (Android semantics, no dedup) — the line names the
  // static half; the dynamic half is the 注册广播接收器() call.
  if (bo.verbose) {
    for (const auto& recv : static_receivers) {
      std::cout << "manifest: static receiver " << recv.name
                << " exported=" << recv.exported << " actions=";
      for (size_t i = 0; i < recv.actions.size(); ++i) {
        if (i != 0) std::cout << ",";
        std::cout << recv.actions[i];
      }
      std::cout << std::endl;
    }
  }
  // Stage 2 (W7 integration): AAR-merge verbose line. The flag is only
  // set when merge_aar_manifests ran (pipeline wiring deferred with
  // DEP-1), so this never prints in stage 2.
  if (bo.verbose && manifest_decl.aar_components_merged) {
    std::cout << "manifest: merged AAR components" << std::endl;
  }

  // ---- 打包：自查 C1–C9 → ZIP → 签名 v1+v2+v3 → 内存内自验 V-S1–V-S5 ----
  // （均在 Packaging::build_apk 内；不过即不写盘）
  auto package_start = std::chrono::steady_clock::now();
  SharedLibrary so;
  so.bytes = linked;
  Packaging packaging(so, manifest_decl, manifest_axml, diags_);
  // D-INT-121：resources.arsc 与清单引用的 icon 同源（同一池），
  // 缺 arsc 时 V-S11 会在 build_apk 内自验失败。D-INT-128：arsc
  // 另含 string/app_name 条目（值即应用 label，与 aapt2/Aster
  // 一致；清单 label 仍保持字面量不变）。
  if (bindings.resource_pool() != nullptr) {
    std::vector<uint8_t> arsc = BuildResourcesArsc(
        cfg.package, *bindings.resource_pool(),
        manifest_decl.effective_label(), diags_);
    if (arsc.empty()) return 1;  // MFT-353 已记
    packaging.set_resources_arsc(std::move(arsc));
  }
  // 签名配置（PKG-1 已冻结为 Packaging::set_signing_config）：debug
  // 用工程目录（packaging 在 <工程>/.tie/debug.keystore 找/建 TIEKEY1
  // 调试密钥）；release 用 --keystore/--key-alias + 已解析口令
  //（cmd_build 在构造 Compilation 前解析：密码文件 > 环境变量）。
  SigningConfig signing;
  signing.release = bo.release;
  signing.sign = bo.sign;  // --no-sign: skip v1+v2+v3 (S2-N29)
  signing.keystore_path = bo.keystore;
  signing.key_alias = bo.key_alias;
  signing.password = bo.keystore_password;
  signing.project_dir = bo.project_dir;
  packaging.set_signing_config(signing);
  packaging.set_abi(bo.abi);
  // D-INT-80: the .so root-symbol check follows the carrier too —
  // Activity mode has no ANativeActivity_onCreate; the root is the
  // JNI entry (same symbol as link_opts.entry_symbol, which is empty
  // in native mode and falls back to ANativeActivity_onCreate there).
  packaging.set_entry_symbol(link_opts.entry_symbol.empty()
                                 ? "ANativeActivity_onCreate"
                                 : link_opts.entry_symbol);
  packaging.set_page_size(static_cast<size_t>(bo.page_size));
  {
    std::vector<std::vector<uint8_t>> dex_bytes;
    for (const DexFile& d : dexes) dex_bytes.push_back(d.bytes);
    packaging.set_dex_files(std::move(dex_bytes));  // 空 = 不写 classes.dex
  }
  // Stage 2 (W7 integration): C4/C5 inputs. dex_classes are the carrier
  // binary names (in stage 2 the DEX holds only carrier classes);
  // project_classes are the app's own IR class names; bindings is
  // borrowed (alive through build_apk()).
  std::vector<std::string> dex_classes;
  for (const CarrierClass& c : dex_backend.carriers().classes)
    dex_classes.push_back(c.binary_name);
  packaging.set_dex_classes(std::move(dex_classes));
  std::vector<std::string> project_classes;
  for (const IrClass& c : ir_module->classes)
    project_classes.push_back(c.qualified_name);
  packaging.set_project_classes(std::move(project_classes));
  packaging.set_bindings(&bindings);
  // D-INT-121: res/ 文件源与 C5 绑定表分开（见 packaging.h）；
  // 池恒在（AttachResourcePool 已接默认图标），无池时不设。
  if (bindings.resource_pool_shared() != nullptr)
    packaging.set_resource_pool(bindings.resource_pool_shared());
  ApkFile apk_file = packaging.build_apk();
  if (diags_.has_errors()) return 1;
  summary_.package_seconds = secondsSince(package_start);
  summary_.self_check_passed = true;

  // ---- 写盘路径 ----
  out_path += ".apk";
  if (!writeFileBytes(out_path, apk_file.bytes)) {
    Diagnostic d;
    d.level = Diagnostic::Level::Error;
    d.code = "CLI-003";
    d.message = "无法写入产物 " + out_path;
    diags_.report(d);
    return 1;
  }
  summary_.output_path = out_path;
  summary_.apk_bytes = apk_file.bytes.size();
  summary_.sha256 = apk_file.sha256.empty()
                        ? sha256_hex(apk_file.bytes.data(), apk_file.bytes.size())
                        : apk_file.sha256;
  summary_.total_seconds = secondsSince(start);
  return 0;
#endif
}

}  // namespace tiedirect
