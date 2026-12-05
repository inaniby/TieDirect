// carrier_classes.h — 生成载体类在绑定表里的合成记录（第 3 段 W10）。
//
// 背景：W5/W6 只生成了 5 个模板载体类的 DEX 形态（`TieDirectWebViewClient`
// 等，`src/backend-dex/carrier_templates.cpp` 的 kTemplateClasses 表），
// 却没给用户侧留构造它们的路——`new <包>.TieDirectWebViewClient()` 在
// sema 报 TD-F-301（绑定表里无此类），于是 WebView/TTS/悬浮窗的演示
// 工程根本写不出来（§10 V8–V11 的事件只能靠事件块触发类生成，实例
// 无从创建；设计 §4.2/§4.3 从未写明用户侧如何实例化载体类，见
// STAGE3-REPORT.md W10 一节的偏差登记）。
//
// 本文件补这一环：在驱动加载绑定表后（`loadBindingsForPipeline`），
// 按应用包名把 5 个载体类以合成 ParsedClass 注入绑定表（只有无参
// 公开 `<init>()V`；父类/接口与模板表一致）。注入后，已有机器全程
// 复用，无需再改 sema/HIR/IR/校验器：
//   - sema：`java_type_from_name` 经绑定表解析 `new` 的类型；
//   - HIR desugar：按 `<init>` 记录决议构造器（is_binding +
//     binding_id），发 Alloc 后的 invoke-direct；
//   - IR 校验：`is_subtype_of` 走绑定表的父类/接口链，载体实例可进
//     `setWebViewClient(WebViewClient)` 等形参槽（否则 TD-I-103）；
//   - IR：`new` 触发载体类生成另由 `build_carriers` 的 Alloc 扫描
//     负责（`carrier_templates.cpp`），与注入无关。
//
// 同步规则：本表的（类名，父类，接口）三元组须与
// `src/backend-dex/carrier_templates.cpp` 的 kTemplateClasses 一致；
// 改动任一表时须同步另一表。两侧各有套件钉住：本表由
// `tests/binding/test_carrier_classes.cpp` 钉住，模板表由
// `tests/dex/test_carrier_templates.cpp` 钉住。
//
// 注入是“合成记录”，不是解析类文件：来源记为 `tiecc:generated`
// （`SourceRef.package_path`），`sha256` 记固定标记
// `generated-carrier`。已存在同名类时跳过注入（不报 BND-131；
// 用户 AAR 里的同名类优先——该形态下 DEX 侧的模板类仍由
// `build_carriers` 生成，同名重复类的冲突由 DEX 侧核对）。
#pragma once

#include <string>

#include "common/diagnostics.h"

namespace tiedirect {

class BindingTable;

// 把 5 个模板载体类注入绑定表（`app_package` 为 [android] package，
// 如 `com.example.webviewdemo`；为空时不注入，返回 true）。
// 已存在同名记录时跳过该类；注入失败（AddParsedClass 报 BND-131
// 以外的情况）返回 false。
bool AddGeneratedCarrierClasses(BindingTable* table,
                                const std::string& app_package,
                                Diagnostics& diags);

// 模板载体类的（类简名，父类二进制名，接口二进制名）表——与
// `carrier_templates.cpp` 的 kTemplateClasses 同表（见文件头同步规则）。
// 接口为空串表示无实现接口。
struct GeneratedCarrierDef {
  const char* simple_name;
  const char* super_name;
  const char* interface_name;
};
const GeneratedCarrierDef* GeneratedCarrierDefs(size_t* count);

}  // namespace tiedirect
