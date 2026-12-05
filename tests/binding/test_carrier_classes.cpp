// Binding route unit tests: generated carrier classes (stage-3 W10).
// AddGeneratedCarrierClasses injects the 5 template carrier classes
// (see src/binding/carrier_classes.h) into a binding table under the
// app package, so user code can `new <pkg>.TieDirectWebViewClient()`
// etc. Usage: test_carrier_classes (no fixture needed).
#include <cstdio>
#include <string>
#include <vector>

#include "binding/binding_table.h"
#include "binding/carrier_classes.h"

using namespace tiedirect;

static int g_checks = 0;
static int g_failures = 0;
static void Check(bool ok, const std::string& name) {
  ++g_checks;
  if (ok) {
    printf("PASS %s\n", name.c_str());
  } else {
    ++g_failures;
    printf("FAIL %s\n", name.c_str());
  }
}

static const ClassRecord* Find(BindingTable& t, const std::string& binary) {
  return t.find_class(binary);
}

int main() {
  // The def table mirrors carrier_templates.cpp's kTemplateClasses
  // (simple name, super, interface) -- pinned here on both sides.
  {
    size_t count = 0;
    const GeneratedCarrierDef* defs = GeneratedCarrierDefs(&count);
    Check(count == 5, "defs: 5 carrier classes");
    Check(std::string(defs[0].simple_name) == "TieDirectWebViewClient" &&
              std::string(defs[0].super_name) ==
                  "android/webkit/WebViewClient" &&
              std::string(defs[0].interface_name).empty(),
          "defs: WebViewClient row");
    Check(std::string(defs[1].simple_name) == "TieDirectWebChromeClient" &&
              std::string(defs[1].super_name) ==
                  "android/webkit/WebChromeClient",
          "defs: WebChromeClient row");
    Check(std::string(defs[2].simple_name) == "TieDirectTtsInitListener" &&
              std::string(defs[2].super_name) == "java/lang/Object" &&
              std::string(defs[2].interface_name) ==
                  "android/speech/tts/TextToSpeech$OnInitListener",
          "defs: TtsInitListener row");
    Check(std::string(defs[3].simple_name) ==
              "TieDirectTtsProgressListener" &&
              std::string(defs[3].super_name) ==
                  "android/speech/tts/UtteranceProgressListener",
          "defs: TtsProgressListener row");
    Check(std::string(defs[4].simple_name) == "TieDirectOverlayListener" &&
              std::string(defs[4].super_name) == "java/lang/Object" &&
              std::string(defs[4].interface_name) ==
                  "android/view/View$OnTouchListener",
          "defs: OverlayListener row");
  }

  // Inject under an app package: all 5 present, <init>()V each.
  {
    Diagnostics d;
    BindingTable t;
    Check(AddGeneratedCarrierClasses(&t, "com.example.demo", d) &&
              !d.has_errors(),
          "inject: ok, no diagnostics");
    Check(t.size() == 5, "inject: 5 records");
    const ClassRecord* c =
        Find(t, "com/example/demo/TieDirectWebViewClient");
    Check(c != nullptr && c->super_name == "android/webkit/WebViewClient",
          "inject: WebViewClient super");
    Check(c != nullptr && c->methods.size() == 1 &&
              c->methods[0].name == "<init>" &&
              c->methods[0].descriptor == "()V" &&
              c->methods[0].is_constructor,
          "inject: WebViewClient <init>()V only");
    const ClassRecord* l =
        Find(t, "com/example/demo/TieDirectTtsInitListener");
    Check(l != nullptr && l->interfaces.size() == 1 &&
              l->interfaces[0] ==
                  "android/speech/tts/TextToSpeech$OnInitListener",
          "inject: TtsInitListener interface");
    Check(Find(t, "com/example/demo/TieDirectOverlayListener") != nullptr,
          "inject: OverlayListener present");
    // Dots in the package become slashes; a second inject is a no-op.
    Check(AddGeneratedCarrierClasses(&t, "com.example.demo", d) &&
              !d.has_errors() && t.size() == 5,
          "inject: second inject skips existing");
  }

  // No package (non-APK build): nothing injected, still ok.
  {
    Diagnostics d;
    BindingTable t;
    Check(AddGeneratedCarrierClasses(&t, "", d) && !d.has_errors() &&
              t.size() == 0,
          "inject: empty package injects nothing");
  }

  // A pre-existing same-name class wins: injection skips it (no
  // BND-131 -- the user's AAR class takes precedence).
  {
    Diagnostics d;
    BindingTable t;
    ParsedClass pre;
    pre.binary_name = "com/example/demo/TieDirectWebViewClient";
    pre.super_name = "android/webkit/WebViewClient";
    ParsedMethod init;
    init.name = "<init>";
    init.descriptor = "()V";
    init.return_type.kind = JvmTypeRef::Kind::Void;
    init.access_flags = 0x0001;
    pre.methods.push_back(init);
    SourceRef src;
    src.package_path = "user.aar";
    src.entry_path = "com/example/demo/TieDirectWebViewClient.class";
    src.sha256 = "user";
    Check(t.AddParsedClass(pre, src, BindingOptions{}, d) && !d.has_errors(),
          "pre-existing: user class added");
    Check(AddGeneratedCarrierClasses(&t, "com.example.demo", d) &&
              !d.has_errors() && t.size() == 5,
          "pre-existing: inject skips it, adds the other 4");
    const ClassRecord* c =
        Find(t, "com/example/demo/TieDirectWebViewClient");
    Check(c != nullptr && !c->sources.empty() &&
              c->sources[0].package_path == "user.aar",
          "pre-existing: user record kept");
  }

  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
