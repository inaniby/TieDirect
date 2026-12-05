// carrier_classes.cpp — 见 carrier_classes.h。
#include "binding/carrier_classes.h"

#include "binding/binding_table.h"
#include "binding/class_file.h"

namespace tiedirect {
namespace {

// 与 `src/backend-dex/carrier_templates.cpp` 的 kTemplateClasses 同表
// （类简名，父类，接口；接口 "" = 无）。改动须同步，见头文件注释。
const GeneratedCarrierDef kDefs[] = {
    {"TieDirectWebViewClient", "android/webkit/WebViewClient", ""},
    {"TieDirectWebChromeClient", "android/webkit/WebChromeClient", ""},
    {"TieDirectTtsInitListener", "java/lang/Object",
     "android/speech/tts/TextToSpeech$OnInitListener"},
    {"TieDirectTtsProgressListener",
     "android/speech/tts/UtteranceProgressListener", ""},
    {"TieDirectOverlayListener", "java/lang/Object",
     "android/view/View$OnTouchListener"},
};

}  // namespace

const GeneratedCarrierDef* GeneratedCarrierDefs(size_t* count) {
  if (count != nullptr) *count = sizeof(kDefs) / sizeof(kDefs[0]);
  return kDefs;
}

bool AddGeneratedCarrierClasses(BindingTable* table,
                                const std::string& app_package,
                                Diagnostics& diags) {
  if (table == nullptr) return false;
  if (app_package.empty()) return true;  // 非 APK 工程：无载体类可注入
  std::string prefix = app_package;
  for (char& c : prefix)
    if (c == '.') c = '/';
  for (const GeneratedCarrierDef& def : kDefs) {
    std::string binary = prefix + "/" + def.simple_name;
    if (table->find_class(binary) != nullptr) continue;  // 已有：跳过
    ParsedClass parsed;
    parsed.binary_name = binary;
    parsed.super_name = def.super_name;
    if (def.interface_name[0] != '\0')
      parsed.interfaces.push_back(def.interface_name);
    parsed.access_flags = 0x0001;  // public
    parsed.major = 52;
    ParsedMethod init;
    init.name = "<init>";
    init.descriptor = "()V";
    init.return_type.kind = JvmTypeRef::Kind::Void;
    init.access_flags = 0x0001;  // public
    parsed.methods.push_back(init);
    parsed.sha256 = "generated-carrier";
    SourceRef source;
    source.package_path = "tiecc:generated";
    source.entry_path = binary + ".class";
    source.sha256 = "generated-carrier";
    if (!table->AddParsedClass(parsed, std::move(source), BindingOptions{},
                               diags))
      return false;
  }
  return true;
}

}  // namespace tiedirect
