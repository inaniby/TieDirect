// 载体模板单测：触发判定、类/方法/字段形态、模板方法体精确码元、
// debug_line 来源、JNI 导出名。
#include <cstdio>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"

using namespace tiedirect;

static int g_checks = 0;
static int g_failures = 0;

#define CHECK(cond)                                                     \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      ++g_failures;                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
    }                                                                   \
  } while (0)

#define CHECK_MSG(cond, msg)                                            \
  do {                                                                  \
    ++g_checks;                                                         \
    if (!(cond)) {                                                      \
      ++g_failures;                                                     \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg);         \
    }                                                                   \
  } while (0)

static IrModule make_ir(const std::vector<std::string>& events,
                        const std::string& package = "com.example.demo",
                        const std::vector<std::string>& binding_refs = {}) {
  IrModule ir;
  ir.module_name = package;
  ir.files = {"活动.t"};
  if (!events.empty()) {
    IrClass cls;
    cls.qualified_name = "活动";
    int n = 1;
    for (const std::string& e : events) {
      IrEventInfo info;
      info.name = e;
      info.number = n++;
      info.handler_name = "活动.窗口." + e;
      cls.events.push_back(info);
      IrFunction fn;
      fn.qualified_name = info.handler_name;
      fn.range = make_range(0, 42, 1);
      ir.functions.push_back(fn);
    }
    ir.classes.push_back(cls);
  }
  ir.binding_refs = binding_refs;
  return ir;
}

static const CarrierMethod* find_method(const CarrierClass& cls,
                                        const std::string& name) {
  for (const CarrierMethod& m : cls.methods) {
    if (m.name == name) return &m;
  }
  return nullptr;
}

static void test_no_events_no_carriers() {
  Diagnostics diags;
  IrModule ir = make_ir({});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.empty());
  CHECK(set.dex_version == 38);
}

static void test_permission_event_builds_activity() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕", "获得返回数据"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 1);
  const CarrierClass& cls = set.classes[0];
  CHECK(cls.binary_name == "com/example/demo/TieDirectActivity");
  CHECK(cls.super_name == "android/app/NativeActivity");
  CHECK(cls.fields.size() == 1);
  CHECK(cls.fields[0].name == "mNativeHandle");
  CHECK(cls.fields[0].type == "J");
  CHECK(cls.fields[0].access_flags == 0x2);  // ACC_PRIVATE
  CHECK(cls.methods.size() == 5);
  const CarrierMethod* init = find_method(cls, "<init>");
  const CarrierMethod* perm = find_method(cls, "onRequestPermissionsResult");
  const CarrierMethod* result = find_method(cls, "onActivityResult");
  const CarrierMethod* nat_perm = find_method(cls, "nativeOnPermissionResult");
  const CarrierMethod* nat_result = find_method(cls, "nativeOnActivityResult");
  CHECK(init != nullptr && perm != nullptr && result != nullptr &&
        nat_perm != nullptr && nat_result != nullptr);
  if (!init || !perm || !result || !nat_perm || !nat_result) return;
  CHECK(init->descriptor == "()V");
  CHECK(init->access_flags == 0x10001);  // PUBLIC|CONSTRUCTOR
  CHECK(init->debug_line == 1);          // 模板自带行（设计 §2.7）
  CHECK(perm->descriptor == "(I[Ljava/lang/String;[I)V");
  CHECK(perm->access_flags == 0x1);
  CHECK(perm->debug_line == 42);  // 事件处理函数行
  CHECK(perm->registers_size == 6);
  CHECK(perm->ins_size == 4);
  CHECK(perm->outs_size == 5);
  CHECK(result->descriptor == "(IILandroid/content/Intent;)V");
  CHECK(result->debug_line == 42);
  CHECK(nat_perm->descriptor == "(JI[Ljava/lang/String;[I)V");
  CHECK(nat_perm->access_flags == 0x109);  // PUBLIC|STATIC|NATIVE
  CHECK(nat_perm->code.empty());
  CHECK(nat_result->descriptor == "(JIILandroid/content/Intent;)V");
  CHECK(nat_result->access_flags == 0x109);
  CHECK(nat_result->code.empty());
}

static void test_broadcast_event_builds_receiver() {
  Diagnostics diags;
  IrModule ir = make_ir({"获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 1);
  const CarrierClass& cls = set.classes[0];
  CHECK(cls.binary_name == "com/example/demo/TieDirectReceiver");
  CHECK(cls.super_name == "android/content/BroadcastReceiver");
  CHECK(cls.fields.size() == 1);
  CHECK(cls.methods.size() == 3);
  const CarrierMethod* recv = find_method(cls, "onReceive");
  const CarrierMethod* nat = find_method(cls, "nativeOnBroadcast");
  CHECK(recv != nullptr && nat != nullptr);
  if (!recv || !nat) return;
  CHECK(recv->descriptor == "(Landroid/content/Context;Landroid/content/Intent;)V");
  CHECK(recv->registers_size == 6);
  CHECK(recv->ins_size == 3);
  CHECK(recv->outs_size == 3);
  CHECK(recv->debug_line == 42);
  CHECK(nat->descriptor == "(JLjava/lang/String;)V");
  CHECK(nat->access_flags == 0x109);
  CHECK(nat->code.empty());
}

static void test_both_events_two_classes() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕", "获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
}

static void test_binding_ref_triggers() {
  {
    Diagnostics diags;
    IrModule ir = make_ir({}, "com.example.demo", {"td_request_permission"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 1);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
  }
  {
    Diagnostics diags;
    IrModule ir = make_ir({}, "com.example.demo", {"td_register_receiver"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 1);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectReceiver");
  }
}

static void test_empty_package_reports_td_d_101() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕"}, "");
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(set.classes.empty());
  CHECK(diags.first_error().code == "TD-D-101");
}

static void test_template_code_units() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕", "获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  DexRefTables t = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  const CarrierClass& act = set.classes[0];
  const CarrierClass& recv = set.classes[1];
  std::string act_desc = "Lcom/example/demo/TieDirectActivity;";
  std::string recv_desc = "Lcom/example/demo/TieDirectReceiver;";
  std::string nat_act_super = "Landroid/app/NativeActivity;";
  std::string act_super = "Landroid/app/Activity;";
  std::string recv_super = "Landroid/content/BroadcastReceiver;";
  std::string intent_desc = "Landroid/content/Intent;";

  const CarrierMethod* init = find_method(act, "<init>");
  CHECK(init != nullptr);
  if (init) {
    int super_init = t.method_index(nat_act_super, "<init>", "()V");
    CHECK(super_init >= 0);
    std::vector<uint16_t> want = {0x1070, static_cast<uint16_t>(super_init),
                                  0x0000, 0x000e};
    CHECK(init->code == want);
  }
  const CarrierMethod* perm = find_method(act, "onRequestPermissionsResult");
  CHECK(perm != nullptr);
  if (perm) {
    int super_idx = t.method_index(nat_act_super, "onRequestPermissionsResult",
                                   "(I[Ljava/lang/String;[I)V");
    int field_idx = t.field_index(act_desc, "mNativeHandle", "J");
    int nat_idx = t.method_index(act_desc, "nativeOnPermissionResult",
                                 "(JI[Ljava/lang/String;[I)V");
    CHECK(super_idx >= 0 && field_idx >= 0 && nat_idx >= 0);
    std::vector<uint16_t> want = {
        0x406f, static_cast<uint16_t>(super_idx), 0x5432,  // invoke-super
        0x2053, static_cast<uint16_t>(field_idx),          // iget-wide v0, v2
        0x5571, static_cast<uint16_t>(nat_idx), 0x4310,    // invoke-static
        0x000e};                                            // return-void
    CHECK(perm->code == want);
    CHECK_MSG(perm->code.back() == 0x000e, "perm 末尾须为 return-void 0x000e");
  }
  const CarrierMethod* result = find_method(act, "onActivityResult");
  CHECK(result != nullptr);
  if (result) {
    int super_idx = t.method_index(act_super, "onActivityResult",
                                   "(IILandroid/content/Intent;)V");
    int field_idx = t.field_index(act_desc, "mNativeHandle", "J");
    int nat_idx = t.method_index(act_desc, "nativeOnActivityResult",
                                 "(JIILandroid/content/Intent;)V");
    CHECK(super_idx >= 0 && field_idx >= 0 && nat_idx >= 0);
    std::vector<uint16_t> want = {
        0x406f, static_cast<uint16_t>(super_idx), 0x5432,
        0x2053, static_cast<uint16_t>(field_idx),
        0x5571, static_cast<uint16_t>(nat_idx), 0x4310,
        0x000e};
    CHECK(result->code == want);
  }
  const CarrierMethod* recv_init = find_method(recv, "<init>");
  CHECK(recv_init != nullptr);
  if (recv_init) {
    int super_init = t.method_index(recv_super, "<init>", "()V");
    CHECK(super_init >= 0);
    std::vector<uint16_t> want = {0x1070, static_cast<uint16_t>(super_init),
                                  0x0000, 0x000e};
    CHECK(recv_init->code == want);
  }
  const CarrierMethod* on_recv = find_method(recv, "onReceive");
  CHECK(on_recv != nullptr);
  if (on_recv) {
    int field_idx = t.field_index(recv_desc, "mNativeHandle", "J");
    int action_idx =
        t.method_index(intent_desc, "getAction", "()Ljava/lang/String;");
    int nat_idx = t.method_index(recv_desc, "nativeOnBroadcast",
                                 "(JLjava/lang/String;)V");
    CHECK(field_idx >= 0 && action_idx >= 0 && nat_idx >= 0);
    std::vector<uint16_t> want = {
        0x3053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v3
        0x106e, static_cast<uint16_t>(action_idx), 0x0005,  // invoke-virtual
        0x020c,                                      // move-result-object v2
        0x3071, static_cast<uint16_t>(nat_idx), 0x0210,  // invoke-static
        0x000e};                                      // return-void
    CHECK(on_recv->code == want);
    // onReceive 不调 super（BroadcastReceiver.onReceive 是抽象方法）。
    for (uint16_t unit : on_recv->code) {
      CHECK_MSG(unit != 0x406f, "onReceive 不得含 invoke-super");
    }
  }
}

static void test_jni_export_name() {
  CHECK(jni_export_name("com.example.demo", "TieDirectActivity",
                        "nativeOnPermissionResult") ==
        "Java_com_example_demo_TieDirectActivity_nativeOnPermissionResult");
  CHECK(jni_export_name("com.ex_ample.demo", "TieDirectReceiver",
                        "nativeOnBroadcast") ==
        "Java_com_ex_1ample_demo_TieDirectReceiver_nativeOnBroadcast");
}

static void test_manifest_decl_overload() {
  Diagnostics diags;
  IrModule ir = make_ir({"获得返回数据"});
  ManifestDecl decl;
  decl.package_name = "com.example.demo";
  CarrierSet set = build_carriers(ir, decl, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 1);
  CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
}

static void test_line_map_entries() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕", "获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  std::vector<LineMapEntry> entries = carrier_line_map(ir, set);
  // 有 code 的方法：Activity <init>/perm/result + Receiver <init>/onReceive。
  CHECK(entries.size() == 5);
  bool found_perm = false;
  bool found_init_template = false;
  for (const LineMapEntry& e : entries) {
    if (e.dex_name ==
        "com/example/demo/TieDirectActivity.onRequestPermissionsResult") {
      found_perm = true;
      CHECK(e.dex_line == 42);
      CHECK(e.file == "活动.t");
      CHECK(e.source == "event");
      CHECK(format_line_map_entry(e) ==
            "com/example/demo/TieDirectActivity.onRequestPermissionsResult "
            "42 -> 活动.t:42");
    }
    if (e.dex_name == "com/example/demo/TieDirectActivity.<init>") {
      found_init_template = true;
      CHECK(e.source == "template");
      CHECK(format_line_map_entry(e) ==
            "com/example/demo/TieDirectActivity.<init> 1 -> template");
    }
  }
  CHECK(found_perm);
  CHECK(found_init_template);
}

int main() {
  test_no_events_no_carriers();
  test_permission_event_builds_activity();
  test_broadcast_event_builds_receiver();
  test_both_events_two_classes();
  test_binding_ref_triggers();
  test_empty_package_reports_td_d_101();
  test_template_code_units();
  test_jni_export_name();
  test_manifest_decl_overload();
  test_line_map_entries();
  std::printf("carrier_templates: %d/%d passed\n", g_checks - g_failures,
              g_checks);
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
