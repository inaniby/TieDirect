// 资源池（第 3 段 W8，设计 §6.2）：合并 R 表 + 1:1 对应检查 + 打包期
// 统一重编号 + R 类字段数据。
//
// 实测依据（2026-12-03，对 /home/hatch/workspace/
// tiecode-compiler-public/stdlibs/安卓基本库/依赖库/ 下 43 个 AAR）：
//   - 全部 R.txt 共 15,114 行；类型分布 styleable 4,744、attr 2,419、
//     style 2,230、id 1,930、dimen 1,327、color 930、drawable 666、
//     layout 357、string 237、anim 107、integer 86、animator 38、
//     interpolator 25、bool 12、xml 5、plurals 1。
//   - 白名单 17 种：anim、animator、attr、bool、color、dimen、drawable、
//     id、integer、interpolator、layout、mipmap、plurals、string、style、
//     styleable、xml。语料中无 raw/font 类型，故不进白名单；
//     未来含这些类型的 AAR 须扩白名单（已知缺口）。mipmap 于第 4 阶段
//     图标修法（D-INT-129）入白名单：应用图标以 app 自有资源进池。
//   - R.txt 值语义：0x0 值行 9,838 行（65%）为“打包期才编号”的占位
//     值；0x7f 值行为库构建时已编号的引用符号旧值，重编号时一律
//     忽略旧值、统一重编；styleable `int` 行为小十进制索引（非 ID）；
//     `int[]` 行为成员 ID 数组。
//
// 与设计 §6.2 的两处偏差（实测证伪，见 STAGE3-REPORT.md W8 节）：
//   (1) 设计称“`res/` 条目与 R.txt 行须一一对应（逐库）”；实测
//       appcompat 单库即多处“行多于条目”（R.txt 是合并符号表，含
//       传递依赖符号与布局内 @+id 隐式声明）。改为合并池比对：
//       以全部已加载库为合并池比对，任一方向缺失报 PKG-451。
//   (2) 设计 §6.2 写 R.txt 格式不符报 BND-135；既有码 BND-151
//       （行格式不符）、BND-152（值格式不符）已覆盖，C-18 不改旧码，
//       BND-135 空闲但不启用。
//
// ID 分配（设计 §6.2）：最终 ID = 0x7f000000 | (type_id << 16) |
// entry_index，type_id 按标量 final 的类型首次出现顺序从 1 起
// （styleable int 行是指索引、int[] 行无最终 ID，均不占 type_id），
// entry_index 按类型从 0 起；仅标量 `int` 行（除 styleable int 行）消耗
// entry_index；styleable int 行值为索引（不变）；`int[]` 行为成员
// ID 数组（成员 i = 索引为 i 的 int 行对应的 attr 最终 ID；`android_`
// 成员取 0——框架 attr ID 无来源，记为已知缺口，须后续接
// android.jar 的 R$attr 常量表；无对应 int 行的位置取 0）。
// 冲突规则 app 优先、依赖列表靠前者优先（第 3 段应用无自有 res/ 与
// R.txt，app 优先实际空转，顺序即依赖声明顺序）。
#ifndef TIEDIRECT_SRC_BINDING_RESOURCE_POOL_H_
#define TIEDIRECT_SRC_BINDING_RESOURCE_POOL_H_

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "binding/r_table.h"
#include "common/diagnostics.h"

namespace tiedirect {

// 资源类型白名单（第 3 段 W8 定稿 16 种；第 4 阶段图标修法 D-INT-129
// 加 mipmap 为 17 种，见文件头实测依据）。白名单外类型报 TD-F-517
//（附可用类型列表）。
extern const char* kResourceTypeWhitelist[];
extern const size_t kResourceTypeWhitelistCount;

// 是否为资源类型白名单成员。
bool IsResourceType(const std::string& type);

// AAR 的 res/ 条目（供打包与 1:1 检查）。
struct ResFileEntry {
  std::string path;              // res/ 内相对路径，如 layout/main.xml
  std::vector<uint8_t> bytes;    // 原始字节（原样打包）
};

// 应用自有资源（第 4 阶段图标修法 D-INT-129）：编译器生成的默认图标
// 或项目配置的自定义图标，以 app 输入进池，排首位（app 优先）。
// 不伪造 R.txt 行：(type, name) 本身即充当 R.txt 行的键。
struct AppResource {
  std::string type;               // 资源类型（白名单内，如 "mipmap"）
  std::string name;               // 符号名（如 "ic_launcher"）
  std::vector<ResFileEntry> files;  // res/ 内条目（路径 + 字节）
};

// 一个 AAR 的资源输入：R 表 + res/ 文件清单 + 是否打包。
struct AarResources {
  std::string aar_path;          // AAR 文件路径（诊断用）
  std::string package;           // R 类包名（驱动在建池前经 read_axml
                                 // 从 manifest_bytes 提取；为空时建池
                                 // 兜底为 tiedirect.res.lib<N>）
  bool packaged = true;          // 不打包=真 时为 false
  RTable rtable;                 // 该库的 R.txt（可为空表）
  std::vector<uint8_t> manifest_bytes;  // AndroidManifest.xml 原字节
  std::vector<ResFileEntry> res_files;  // res/ 内全部条目
};

// 重编号后一个资源符号的最终形态。
struct FinalResource {
  std::string type;              // 资源类型（白名单内）
  std::string name;              // 符号名
  uint32_t final_id = 0;         // 最终 ID（0x7f........）；styleable
                                 // int 行为小十进制索引
  bool is_array = false;         // int[] 行
  bool is_styleable_index = false;  // styleable int 行
  std::vector<uint32_t> array_values;  // int[] 行的成员最终 ID
  size_t winner_library = 0;     // 优胜库在输入列表中的下标
  std::string winner_aar;        // 优胜库 AAR 路径
  bool is_app = false;           // true = 应用自有资源（D-INT-129 图标）
                                 // 优胜，无对应库；winner_library 无意义
};

// 每库摘要（--verbose 资源重编号行用）。
struct LibraryResourceSummary {
  std::string aar_path;
  size_t rtxt_rows = 0;
  uint32_t min_final_id = 0;
  uint32_t max_final_id = 0;
  size_t res_files = 0;
};

// 从一条 res/ 文件内容抽取的声明（供 verify-apk V-S9 复用，与池内
// 1:1 检查同一规则）：文件型 (类型, stem)、值型声明、attr 名、id 名。
struct ResourceDeclarations {
  std::vector<std::pair<std::string, std::string>> declared;
  std::vector<std::string> attrs;
  std::vector<std::string> ids;
  // enum/flag 名：只作 `int id` 行的正向证据（aapt 会为 enum 名发
  // `int id` 行）；反向不要求 enum 名有行。
  std::vector<std::string> enum_names;
};

// 抽取一条 res/ 文件（res/ 内相对路径 + 原始字节）的声明：values
// XML 扫声明；非 values XML 扫 @+id/enum/flag；文件型记 (类型, stem)
//（anim↔animator 交叉核对由调用方做）。文本 XML 与二进制 AXML 均
// 支持；非 XML 文件只记文件型。
ResourceDeclarations ExtractResourceDeclarations(
    const std::string& res_path, const std::vector<uint8_t>& bytes);

// 资源池：合并全部已加载库的 R 表，1:1 对应检查，统一重编号。
class ResourcePool {
 public:
  // 输入须按加载顺序（依赖声明顺序）；app 自有资源（第 3 段无）排首位。
  // BuildTables：合并 + 重编号（不做 1:1 检查）；成功返回 true。
  // CheckCorrespondence：合并池 1:1 检查；缺失即报 PKG-451 并返回 false。
  // Build = BuildTables + CheckCorrespondence（驱动入口）。
  // 1:1 对应缺失清单（合并池口径，供测试与诊断用）。
  struct CorrespondenceMisses {
    std::vector<std::string> forward;  // R.txt 行无对应 res/ 条目或声明
    std::vector<std::string> reverse;  // res/ 条目或声明无对应 R.txt 行
  };
  CorrespondenceMisses ComputeMisses() const;

  // ---- 应用自有资源（D-INT-129 图标）----
  // AddAppResource 须在 Build 之前调：同 (type, name) 的 app 输入唯一，
  // 后调的覆盖先调的（不并存）；非白名单类型在建表时跳过（与 R.txt 行
  // 同款口径）。BuildTables 先以 app 输入播种 finals_（排首位、app
  // 优先），再处理各库 R.txt 行。
  void AddAppResource(const std::string& type, const std::string& name,
                      std::vector<ResFileEntry> files);
  const std::vector<AppResource>& app_resources() const {
    return app_resources_;
  }
  // 取 (type, name) 最终条目的 res/ 文件（供 ARSC writer 复用池的
  // (type, name, id, 文件) 映射）：app 条目取 app_resources_ 的文件；
  // 库条目取胜出库中声明出该 (type, name) 的文件（与 1:1 检查同款
  // 抽取口径）。条目不存在或无文件返回空。
  std::vector<ResFileEntry> FilesForResource(const std::string& type,
                                             const std::string& name) const;

  bool BuildTables(const std::vector<AarResources>& libs, Diagnostics& diags);
  bool CheckCorrespondence(Diagnostics& diags);
  bool Build(const std::vector<AarResources>& libs, Diagnostics& diags);

  // 按 (type, name) 查最终符号；无则返回 nullptr。styleable int 行
  // （is_styleable_index）与 int[] 行（is_array）均可查到。
  const FinalResource* Find(const std::string& type,
                            const std::string& name) const;

  // 某库的 R 类字段：该库 R.txt 全部行对应的符号，值取合并优胜者的
  // 最终 ID（即本库的符号若被更靠前的库抢占，R 类字段值仍为优胜者
  // 的最终 ID，与 Java 侧 aapt 行为一致）。
  std::vector<FinalResource> LibrarySymbols(size_t library_index) const;

  const std::vector<AarResources>& libraries() const { return libs_; }
  const std::vector<FinalResource>& finals() const { return finals_; }
  const std::vector<LibraryResourceSummary>& summaries() const {
    return summaries_;
  }
  // 已打包库的 res/ 文件清单（按 res/ 内路径字典序，供打包）。
  // 应用自有资源排在前面：同路径时 app 胜出（首个胜出）。
  std::vector<ResFileEntry> PackagedResFiles() const;
  bool empty() const {
    return finals_.empty() && libs_.empty() && app_resources_.empty();
  }

 private:
  std::vector<AarResources> libs_;
  std::vector<AppResource> app_resources_;
  std::vector<FinalResource> finals_;
  std::vector<LibraryResourceSummary> summaries_;
  // (type + '\0' + name) → finals_ 下标（建表后一次性建好）。
  std::unordered_map<std::string, size_t> index_;
};

}  // namespace tiedirect

#endif  // TIEDIRECT_SRC_BINDING_RESOURCE_POOL_H_
