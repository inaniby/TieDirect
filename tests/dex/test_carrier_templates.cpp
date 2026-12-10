// 载体模板单测：触发判定、类/方法/字段形态、模板方法体精确码元、
// debug_line 来源、JNI 导出名。
#include <algorithm>  // D-INT-97：std::find（接口断言）
#include <cstdio>
#include <cstring>  // D-INT-115：strcmp（dispatch 码元数按方法名分）
#include <memory>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_backend.h"  // D-INT-80：DexBackend 全程出 DEX 测试
#include "backend-dex/dex_emit.h"
#include "backend-dex/dex_verify.h"
#include "binding/binding_table.h"
#include "binding/class_file.h"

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
  CHECK(cls.fields.size() == 26);  // mNativeHandle + 25 debug 字段（S4-DBG；S4-SF：+ scaled_density/win_w/win_h/expanded/8 Paint）
  CHECK(cls.fields[0].name == "mNativeHandle");
  CHECK(cls.fields[0].type == "J");
  CHECK(cls.fields[0].access_flags == 0x2);  // ACC_PRIVATE
  CHECK(cls.methods.size() == 21);  // 第 4 阶段 C13：+ nativeOnTaskEvent；S4-CF-N2 (a)：+ onCreate 包装；S4-CF-N4 (b)：+ 2 dispatch 覆写 + 2 native 声明；S4-DBG：+ 7 native 声明 + 6 debug 方法；D-INT-115：+ 1 dispatch 探针 native 声明；S4-SF：− 7 旧 debug native + 1 nativeOnDebugLog + 2 绘制方法
  const CarrierMethod* init = find_method(cls, "<init>");
  const CarrierMethod* perm = find_method(cls, "onRequestPermissionsResult");
  const CarrierMethod* result = find_method(cls, "onActivityResult");
  const CarrierMethod* nat_perm = find_method(cls, "nativeOnPermissionResult");
  const CarrierMethod* nat_result = find_method(cls, "nativeOnActivityResult");
  const CarrierMethod* nat_task = find_method(cls, "nativeOnTaskEvent");
  CHECK(init != nullptr && perm != nullptr && result != nullptr &&
        nat_perm != nullptr && nat_result != nullptr &&
        nat_task != nullptr);
  if (!init || !perm || !result || !nat_perm || !nat_result || !nat_task)
    return;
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
  // 第 4 阶段 C13：任务事件通用转发声明（每类一份；native 方法，
  // verify_carrier_platform 的 native 跳过规则已覆盖——见 D-73）。
  CHECK(nat_task->descriptor == "(JIJ)V");
  CHECK(nat_task->access_flags == 0x109);  // PUBLIC|STATIC|NATIVE
  CHECK(nat_task->code.empty());
}

static void test_broadcast_event_builds_receiver() {
  Diagnostics diags;
  IrModule ir = make_ir({"获得广播"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  // 第 3 段 W5：只建接收器的应用仍补 TieDirectActivity 作锚点——
  // 运行时经 Activity 运行时类名派生接收器类名再 loadClass
  // （D-INT-42）；无锚点时接收器 native 注册不到，注册广播接收器
  // 在真机上返回假。Activity 在前、接收器在后（骨架压入顺序）。
  CHECK(set.classes.size() == 2);
  CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
  const CarrierClass& cls = set.classes[1];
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
  CHECK(recv->outs_size == 4);  // 第 3 段 W6：invoke-static 4 参
  CHECK(recv->debug_line == 42);
  CHECK(nat->descriptor == "(JLjava/lang/String;Landroid/content/Intent;)V");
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

// Stage 3 (W9, §7.3): a statically-declared receiver forces
// TieDirectReceiver even when the IR never asks for it (no #获得广播
// event, no register_receiver call) — otherwise the manifest would
// point at a class the DEX does not contain (C5 MFT-341). The
// Activity anchor is still added (same rule as the event trigger).
static void test_static_receiver_flag_builds_receiver() {
  {
    Diagnostics diags;
    IrModule ir = make_ir({});
    CarrierSet set =
        build_carriers(ir, ir.module_name, nullptr, diags, true);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 2);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
    CHECK(set.classes[1].binary_name == "com/example/demo/TieDirectReceiver");
    CHECK(set.classes[1].super_name == "android/content/BroadcastReceiver");
  }
  {
    // Flag off + no IR need: still no carriers (greeting shape).
    Diagnostics diags;
    IrModule ir = make_ir({});
    CarrierSet set =
        build_carriers(ir, ir.module_name, nullptr, diags, false);
    CHECK(!diags.has_errors());
    CHECK(set.classes.empty());
  }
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
    // 第 3 段 W5：接收器触发同样补 Activity 锚点（见上）。
    CHECK(set.classes.size() == 2);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
    CHECK(set.classes[1].binary_name == "com/example/demo/TieDirectReceiver");
  }
  {
    // 第 3 段 W6：启动活动并等待返回的内置名同样触发 Activity 载体
    // （needs_activity 的 start_activity_for_result 分支）。
    Diagnostics diags;
    IrModule ir =
        make_ir({}, "com.example.demo", {"td_start_activity_for_result"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 1);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
  }
  {
    // 第 4 阶段 C9：只调任务形态 请求权限（无事件块、无事件形态调用）
    // 同样触发 Activity 载体，且含 onRequestPermissionsResult 转发
    // （回调经 JNI 回原生分发给挂起任务；见 D-70）。
    Diagnostics diags;
    IrModule ir =
        make_ir({}, "com.example.demo", {"td_request_permission_task"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 1);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
    const CarrierMethod* perm =
        find_method(set.classes[0], "onRequestPermissionsResult");
    const CarrierMethod* nat_perm =
        find_method(set.classes[0], "nativeOnPermissionResult");
    CHECK(perm != nullptr && nat_perm != nullptr);
    if (perm != nullptr)
      CHECK(perm->descriptor == "(I[Ljava/lang/String;[I)V");
    if (nat_perm != nullptr)
      CHECK(nat_perm->descriptor == "(JI[Ljava/lang/String;[I)V");
  }
  {
    // 第 3 段 W6：只写 #获得返回数据 事件块（无内置调用）同样触发
    // Activity 载体（needs_activity 的事件名分支）。
    Diagnostics diags;
    IrModule ir = make_ir({"获得返回数据"}, "com.example.demo");
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 1);
    CHECK(set.classes[0].binary_name == "com/example/demo/TieDirectActivity");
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
    int task_idx =
        t.method_index(act_desc, "nativeOnTaskEvent", "(JIJ)V");
    CHECK(super_idx >= 0 && field_idx >= 0 && nat_idx >= 0 &&
          task_idx >= 0);
    std::vector<uint16_t> want = {
        0x406f, static_cast<uint16_t>(super_idx), 0x5432,  // invoke-super
        0x2053, static_cast<uint16_t>(field_idx),          // iget-wide v0, v2
        0x5571, static_cast<uint16_t>(nat_idx), 0x4310,    // invoke-static
        // 第 4 阶段 C13：通用任务事件转发（既有转发之后）：
        // int-to-long v4, v3（requestCode 作登记句柄）；
        // const/4 v2, 2（事件号 TD_EVENT_PERMISSION_RESULT）；
        // invoke-static {v0,v1,v2,v4,v5} nativeOnTaskEvent。
        0x3481, 0x2212,
        0x5571, static_cast<uint16_t>(task_idx), 0x4210,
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
                                 "(JLjava/lang/String;Landroid/content/Intent;)V");
    CHECK(field_idx >= 0 && action_idx >= 0 && nat_idx >= 0);
    std::vector<uint16_t> want = {
        0x3053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v3
        0x106e, static_cast<uint16_t>(action_idx), 0x0005,  // invoke-virtual
        0x020c,                                      // move-result-object v2
        0x4071, static_cast<uint16_t>(nat_idx), 0x5210,  // invoke-static 4 参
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
  // 有 code 的方法：Activity <init>/perm/result + Receiver
  // <init>/onReceive + 原生 onCreate 包装（S4-CF-N2 (a)，模板行）
  // + 原生 dispatch ×2（S4-CF-N4 (b)，模板行）
  // + 8 debug 方法（S4-DBG：setup/onClick/doFrame/3 surface 回调；
  // S4-SF：+ drawDebugRibbon/drawDebugPanel）。
  CHECK(entries.size() == 16);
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

// --- synthetic inner classes / lifecycle overrides (stage-3 W3) ---------
// Hand-built IR mirroring the pipeline output for:
//   view.setOnClickListener(new View.OnClickListener() {
//     void onClick(View v) { #标题; n; } })   (captures: text + int)
//   protected void onCreate(Bundle savedInstanceState) { ... }
// (in the Activity-derived class 示例.演示.主窗口).

static IrType i32_type() {
  IrType t;
  t.kind = IrTypeKind::I32;
  return t;
}
static IrType text_type() {
  IrType t;
  t.kind = IrTypeKind::Text;
  return t;
}
static IrType void_type() { return IrType{}; }
static IrType class_type(const std::string& name,
                         std::optional<bool> has_dex_form = std::nullopt) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
  // B2-3: the DEX-form flag rides the type; call sites that build a
  // field type must pass it (a Java class has a DEX form, a .t class
  // does not) — ir_carrier_field_descriptor fails an unresolved flag
  // closed ("") and the carrier skips the field.
  t.has_dex_form = has_dex_form;
  return t;
}

static IrModule make_synth_ir() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"主.t"};
  IrSyntheticClass sc;
  sc.qualified_name = "示例.主窗口$1";
  sc.super_name = "java.lang.Object";
  sc.interfaces = {"java.lang.Runnable"};
  IrField cap_n;
  cap_n.name = "__cap_n";
  cap_n.type = i32_type();
  IrField cap_t;
  cap_t.name = "__capref_0";
  cap_t.type = text_type();
  sc.captured_fields = {cap_n, cap_t};
  IrFunction run;
  run.qualified_name = "示例.主窗口$1.run";
  run.class_name = "示例.主窗口$1";
  run.signature.return_type = void_type();
  run.signature.has_this = true;
  run.signature.this_type = class_type("示例.主窗口$1");
  run.signature.name = "run";
  run.signature.qualified_name = "示例.主窗口$1.run";
  run.params = {IrParam{"本对象", class_type("示例.主窗口$1"), 0}};
  run.range = make_range(0, 10, 1);
  sc.methods.push_back(run);
  ir.synthetic_classes.push_back(sc);
  IrFunction on_create;
  on_create.qualified_name = "示例.演示.主窗口.onCreate";
  on_create.class_name = "示例.演示.主窗口";
  on_create.is_lifecycle_override = true;
  on_create.signature.return_type = void_type();
  on_create.signature.has_this = true;
  on_create.signature.this_type = class_type("示例.演示.主窗口");
  on_create.signature.params = {class_type("android/os/Bundle")};
  on_create.signature.name = "onCreate";
  on_create.signature.qualified_name = "示例.演示.主窗口.onCreate";
  on_create.params = {
      IrParam{"本对象", class_type("示例.演示.主窗口"), 0},
      IrParam{"savedInstanceState", class_type("android/os/Bundle"), 1}};
  on_create.range = make_range(0, 20, 1);
  ir.functions.push_back(on_create);
  return ir;
}

static const CarrierClass* find_class(const CarrierSet& set,
                                      const std::string& binary_name) {
  for (const CarrierClass& cls : set.classes)
    if (cls.binary_name == binary_name) return &cls;
  return nullptr;
}

static void test_synthetic_class_builds_carrier() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);  // TieDirectActivity + synthetic
  const CarrierClass* synth = find_class(set, "示例/主窗口$1");
  CHECK(synth != nullptr);
  if (synth == nullptr) return;
  CHECK(synth->super_name == "java/lang/Object");
  CHECK(synth->interfaces.size() == 1);
  CHECK(synth->interfaces[0] == "java/lang/Runnable");
  CHECK(synth->fields.size() == 2);
  CHECK(synth->fields[0].name == "__cap_n");
  CHECK(synth->fields[0].type == "I");
  CHECK(synth->fields[0].access_flags == 0x12);  // PRIVATE|FINAL
  CHECK(synth->fields[1].name == "__capref_0");
  CHECK(synth->fields[1].type == "Ljava/lang/String;");
  CHECK(synth->fields[1].access_flags == 0x12);
  const CarrierMethod* init = find_method(*synth, "<init>");
  CHECK(init != nullptr);
  if (init != nullptr) {
    CHECK(init->descriptor == "(ILjava/lang/String;)V");
    CHECK(init->access_flags == 0x10001);  // PUBLIC|CONSTRUCTOR
    CHECK(init->registers_size == 3);      // this + int + ref
    CHECK(init->ins_size == 3);
    CHECK(init->outs_size == 1);
    CHECK(init->debug_line == 1);
    // Exact <init> body: invoke-direct super <init>; iput v1,v0,__cap_n;
    // iput-object v2,v0,__capref_0; return-void. Field/method indices
    // come from the tables (never hardcoded).
    DexRefTables t = build_ref_tables(set, diags);
    CHECK(!diags.has_errors());
    int super_idx = t.method_index("Ljava/lang/Object;", "<init>", "()V");
    int field_n = t.field_index("L示例/主窗口$1;", "__cap_n", "I");
    int field_t = t.field_index("L示例/主窗口$1;", "__capref_0",
                                "Ljava/lang/String;");
    CHECK(super_idx >= 0 && field_n >= 0 && field_t >= 0);
    std::vector<uint16_t> want = {
        0x1070, static_cast<uint16_t>(super_idx), 0x0000,
        0x0159, static_cast<uint16_t>(field_n),  // iput v1, v0
        0x025b, static_cast<uint16_t>(field_t),  // iput-object v2, v0
        0x000e};
    CHECK(init->code == want);
  }
  const CarrierMethod* run = find_method(*synth, "run");
  CHECK(run != nullptr);
  if (run != nullptr) {
    CHECK(run->descriptor == "()V");
    CHECK(run->access_flags == 0x1);  // PUBLIC
    // 第 3 段 W4：run 体由 IR→Dalvik 编译（非 W3 桩体）；
    // 寄存器布局 = scratch v0–v2 + ins（this）= 4（W3 桩体为 1）。
    CHECK(run->registers_size == 4);
    CHECK(run->ins_size == 1);
    CHECK(run->debug_line == 10);
    CHECK(run->code == std::vector<uint16_t>{0x000e});  // 空体：return-void
  }
  // Lifecycle override on the Activity.
  const CarrierClass* act =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(act != nullptr);
  if (act == nullptr) return;
  // S4-CF-N3：原生模式下用户 onCreate 改名 onCreate$td（包装体
  // onCreate 另见 CF-1 单测）；用户体形态断言改查 onCreate$td。
  const CarrierMethod* on_create = find_method(*act, "onCreate$td");
  CHECK(on_create != nullptr);
  if (on_create != nullptr) {
    CHECK(on_create->descriptor == "(Landroid/os/Bundle;)V");
    CHECK(on_create->access_flags == 0x4);  // PROTECTED (parent table)
    // 第 3 段 W4：onCreate 体由 IR→Dalvik 编译（非 W3 桩体）；
    // 寄存器布局 = scratch v0–v2 + ins（this + Bundle）= 5（W3 桩体为 2）。
    CHECK(on_create->registers_size == 5);
    CHECK(on_create->ins_size == 2);
    CHECK(on_create->debug_line == 20);
    CHECK(on_create->code == std::vector<uint16_t>{0x000e});
  }
}

static void test_synthetic_only_implies_activity() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  ir.functions.clear();  // no lifecycle override, no events: only synth
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "示例/主窗口$1") != nullptr);
}

// 第 3 段 W11：仅含 $code 合成方法的模块。$Code 持有类须隐含 Activity
// 锚点——清单（无 DEX 时主活动为 NativeActivity、有 DEX 时为
// TieDirectActivity）与 V-S7 自验都要求 DEX 含活动锚点；修前
// build_carriers 的提前返回跳过 attach_synthetic_classes，$Code 类
// 根本不进 DEX（W11 测试暴露）。
static IrModule make_code_holder_ir() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"主.t"};
  IrCodeHolder holder;
  holder.qualified_name = "示例.主窗口$Code";
  IrFunction code;
  code.qualified_name = "示例.主窗口$Code.$code$0";
  code.class_name = "示例.主窗口$Code";
  code.signature.return_type = void_type();
  code.signature.is_static = true;
  code.signature.name = "$code$0";
  code.signature.qualified_name = code.qualified_name;
  code.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction ret;
  ret.op = IrOp::Return;
  ret.range = make_range(0, 10, 1);
  bb.instructions.push_back(ret);
  code.blocks.push_back(bb);
  holder.methods.push_back(code);
  ir.code_holders.push_back(holder);
  return ir;
}

static void test_code_holder_only_implies_activity() {
  Diagnostics diags;
  IrModule ir = make_code_holder_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "示例/主窗口$Code") != nullptr);
}

// D-INT-56: 活动类的 DEX 可见实例字段物化为载体 Activity 的实例字段
// （$code 方法与生命周期覆写在 DEX 侧读写它们；结绳活动类在 DEX
// 里无 class_def）。无 DEX 描述符的类型（Ptr/Task）与静态字段不
// 物化；字段为 public（$Code 持有类与载体不在同一包）。
static void test_activity_fields_materialized_on_carrier() {
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.ttsdemo";
  ir.files = {"主.t"};
  IrClass cls;
  cls.qualified_name = "示例.语音演示.语音演示";
  cls.base_name = "结绳.安卓.活动";
  IrField f_voice;
  f_voice.name = "语音";
  // B2-3: android.speech.tts.TextToSpeech is a real Java class (DEX
  // form) — the flag must be set, or the carrier drops the field.
  f_voice.type = class_type("android.speech.tts.TextToSpeech", true);
  cls.fields.push_back(f_voice);
  IrField f_title;
  f_title.name = "标题";
  f_title.type = text_type();
  cls.fields.push_back(f_title);
  // D-INT-102：任务<…> 类型活动字段以 J（原生句柄）物化在载体上；
  // 旧行为（ir_type_descriptor 返 ""）跳过它，运行时 GetFieldID
  // 查不到、td_activity_field_get/set 报 bad name/sig id。
  IrField f_task;
  f_task.name = "长任务外";
  f_task.type.kind = IrTypeKind::Task;
  cls.fields.push_back(f_task);
  IrField f_handle;
  f_handle.name = "句柄";
  f_handle.type.kind = IrTypeKind::Ptr;
  cls.fields.push_back(f_handle);
  IrField f_count;
  f_count.name = "计数";
  f_count.type = i32_type();
  f_count.is_static = true;
  cls.fields.push_back(f_count);
  ir.classes.push_back(cls);
  IrCodeHolder holder;
  holder.qualified_name = "示例.语音演示.语音演示$Code";
  IrFunction code;
  code.qualified_name = "示例.语音演示.语音演示$Code.$code$0";
  code.class_name = "示例.语音演示.语音演示$Code";
  code.signature.return_type = void_type();
  code.signature.is_static = true;
  code.signature.name = "$code$0";
  code.signature.qualified_name = code.qualified_name;
  code.range = make_range(0, 10, 1);
  IrBasicBlock bb;
  bb.id = 0;
  IrInstruction ret;
  ret.op = IrOp::Return;
  ret.range = make_range(0, 10, 1);
  bb.instructions.push_back(ret);
  code.blocks.push_back(bb);
  holder.methods.push_back(code);
  ir.code_holders.push_back(holder);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* activity =
      find_class(set, "com/example/ttsdemo/TieDirectActivity");
  CHECK(activity != nullptr);
  if (activity == nullptr) return;
  // mNativeHandle + 语音 + 标题 + 长任务外（J）；句柄（Ptr）与计数
  // （static）不物化；S4-DBG：再加 25 个 debug 字段（S4-SF：
  // + scaled_density/win_w/win_h/expanded/8 Paint）。
  CHECK(activity->fields.size() == 29);
  const CarrierField* voice = nullptr;
  const CarrierField* title = nullptr;
  const CarrierField* task = nullptr;
  for (const CarrierField& f : activity->fields) {
    if (f.name == "语音") voice = &f;
    if (f.name == "标题") title = &f;
    if (f.name == "长任务外") task = &f;
  }
  CHECK(voice != nullptr && title != nullptr && task != nullptr);
  if (voice != nullptr) {
    CHECK(voice->type == "Landroid/speech/tts/TextToSpeech;");
    CHECK(voice->access_flags == 0x1);  // ACC_PUBLIC
  }
  if (title != nullptr) {
    CHECK(title->type == "Ljava/lang/String;");
    CHECK(title->access_flags == 0x1);
  }
  if (task != nullptr) {
    CHECK(task->type == "J");
    CHECK(task->access_flags == 0x1);
  }
}

// 第 3 段 W11：合成类捕获 任务<T> 字段 → TD-D-107。任务/指针无 DEX
// 描述符（ir_type_descriptor 返回空串），attach_synthetic_classes
// 须报错；既有 test_dex_emit.cpp 的 TD-D-107 用例只覆盖空字段类型
// 形态，未覆盖捕获形态。
static void test_task_capture_td_d_107() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  ir.functions.clear();  // 仅留合成类
  IrType task_type;
  task_type.kind = IrTypeKind::Task;
  IrField cap_task;
  cap_task.name = "__captured_task";
  cap_task.type = task_type;
  ir.synthetic_classes[0].captured_fields.push_back(cap_task);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(!diags.all().empty() &&
        diags.first_error().code == "TD-D-107");
}

// 第 3 段 W11：W3 遗留另一半——捕获 Ptr 字段同样无 DEX 描述符 →
// TD-D-107（与 Task 对照；ir_type_descriptor 对 Task/Ptr 均返 ""）。
static void test_ptr_capture_td_d_107() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  ir.functions.clear();  // 仅留合成类
  IrType ptr_type;
  ptr_type.kind = IrTypeKind::Ptr;
  IrField cap_ptr;
  cap_ptr.name = "__captured_ptr";
  cap_ptr.type = ptr_type;
  ir.synthetic_classes[0].captured_fields.push_back(cap_ptr);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(!diags.all().empty() &&
        diags.first_error().code == "TD-D-107");
}

static BindingTable make_conflict_bindings() {
  BindingTable t;
  Diagnostics d;
  BindingOptions opts;
  ParsedClass pc;
  pc.binary_name = "示例/主窗口$1";
  pc.super_name = "java/lang/Object";
  pc.access_flags = 0x0021;
  pc.major = 52;
  pc.sha256 = "test-conflict";
  SourceRef src;
  src.package_path = "test.jar";
  src.entry_path = "示例/主窗口$1.class";
  src.major = 52;
  t.AddParsedClass(pc, src, opts, d);
  return t;
}

static void test_synthetic_class_conflict_binding_td_d_121() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  BindingTable bindings = make_conflict_bindings();
  CarrierSet set = build_carriers(ir, ir.module_name, &bindings, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-121");
  CHECK(set.classes.empty());
}

static void test_synthetic_class_conflict_skeleton_td_d_121() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  // Two synthetic classes with the same name: the second attach hits
  // the skeleton's own classes.
  ir.synthetic_classes.push_back(ir.synthetic_classes[0]);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-121");
  CHECK(set.classes.empty());
}

static void test_synthetic_init_super_args_td_d_109() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  // 第 3 段 W4：带参父类构造已做实（W3 的“一律 TD-D-109”已解除），
  // super <init> 引用由 attach 的 fixup 进表，method_index 自证，
  // 故“父类无此 <init>”在载体层不再报 TD-D-109（存在性由 HIR 的
  // <init> 决议把关）。载体层活的 TD-D-109 是 count 与 types 不一
  // 致（IR 不一致，fill 不得按 count 下标空 types 向量——曾段错误）。
  ir.synthetic_classes[0].super_ctor_arg_count = 1;
  ir.synthetic_classes[0].super_ctor_arg_types = {};
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-109");
  CHECK(set.classes.empty());
}

// ---- 第 3 段 W5：模板 5 类 + JS 接口类 + 平台校验 ----

static void test_webview_client_trigger_and_shape() {
  {
    Diagnostics diags;
    IrModule ir = make_ir({"网页加载完毕", "网页加载失败"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    // 事件触发：Activity 锚点 + WebViewClient。
    CHECK(set.classes.size() == 2);
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectWebViewClient");
    CHECK(cls != nullptr);
    if (cls == nullptr) return;
    CHECK(cls->super_name == "android/webkit/WebViewClient");
    CHECK(cls->interfaces.empty());
    CHECK(cls->fields.size() == 1);
    CHECK(cls->methods.size() == 7);  // <init> + 3 覆写 + 3 native
    const CarrierMethod* finished = find_method(*cls, "onPageFinished");
    const CarrierMethod* error = find_method(*cls, "onReceivedError");
    const CarrierMethod* override = find_method(*cls, "shouldOverrideUrlLoading");
    const CarrierMethod* n1 = find_method(*cls, "nativeOnPageFinished");
    const CarrierMethod* n2 = find_method(*cls, "nativeOnReceivedError");
    const CarrierMethod* n3 =
        find_method(*cls, "nativeShouldOverrideUrlLoading");
    CHECK(finished != nullptr && error != nullptr && override != nullptr &&
          n1 != nullptr && n2 != nullptr && n3 != nullptr);
    if (!finished || !error || !override || !n1 || !n2 || !n3) return;
    CHECK(finished->descriptor ==
          "(Landroid/webkit/WebView;Ljava/lang/String;)V");
    CHECK(finished->calls_super);
    CHECK(finished->debug_line == 42);  // 事件处理函数行
    CHECK(finished->registers_size == 5);
    CHECK(finished->ins_size == 3);
    CHECK(finished->outs_size == 4);  // max(ins 3, native 4 参寄存器)
    CHECK(error->descriptor ==
          "(Landroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V");
    CHECK(error->calls_super);
    CHECK(error->registers_size == 7);  // 2 + ins(5)；洗牌复用已死的 this 槽
    CHECK(error->ins_size == 5);
    CHECK(error->outs_size == 6);  // max(ins 5, native 6 参寄存器)
    CHECK(override->descriptor ==
          "(Landroid/webkit/WebView;Ljava/lang/String;)Z");
    CHECK(!override->calls_super);  // 布尔回调：native 定夺，不调 super
    CHECK(n1->descriptor ==
          "(JLandroid/webkit/WebView;Ljava/lang/String;)V");
    CHECK(n1->access_flags == 0x109);
    CHECK(n2->descriptor ==
          "(JLandroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V");
    CHECK(n3->descriptor ==
          "(JLandroid/webkit/WebView;Ljava/lang/String;)Z");
  }
  {
    // 绑定调用触发（setWebViewClient），无事件订阅也建类。
    Diagnostics diags;
    IrModule ir = make_ir({}, "com.example.demo", {"setWebViewClient"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.size() == 2);
    CHECK(find_class(set, "com/example/demo/TieDirectWebViewClient") !=
          nullptr);
  }
}

static void test_webchrome_client_trigger_and_shape() {
  Diagnostics diags;
  IrModule ir = make_ir({"网页加载进度", "网页脚本弹窗"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectWebChromeClient");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(cls->super_name == "android/webkit/WebChromeClient");
  CHECK(cls->interfaces.empty());
  CHECK(cls->methods.size() == 7);
  const CarrierMethod* progress = find_method(*cls, "onProgressChanged");
  const CarrierMethod* alert = find_method(*cls, "onJsAlert");
  const CarrierMethod* confirm = find_method(*cls, "onJsConfirm");
  CHECK(progress != nullptr && alert != nullptr && confirm != nullptr);
  if (!progress || !alert || !confirm) return;
  CHECK(progress->descriptor == "(Landroid/webkit/WebView;I)V");
  CHECK(progress->calls_super);
  CHECK(alert->descriptor ==
        "(Landroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
        "Landroid/webkit/JsResult;)Z");
  CHECK(!alert->calls_super);  // 只转事件，不替用户弹框
  CHECK(confirm->descriptor == alert->descriptor);
  CHECK(!confirm->calls_super);
  CHECK(find_method(*cls, "nativeOnProgressChanged") != nullptr);
  CHECK(find_method(*cls, "nativeOnJsAlert") != nullptr);
  CHECK(find_method(*cls, "nativeOnJsConfirm") != nullptr);
}

static void test_tts_listeners_trigger_and_shape() {
  Diagnostics diags;
  IrModule ir = make_ir({}, "com.example.demo", {"TextToSpeech"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  // TextToSpeech 绑定调用触发 init 监听器；progress 监听器另由
  // setOnUtteranceProgressListener / 朗读事件触发。
  CHECK(set.classes.size() == 2);
  const CarrierClass* init =
      find_class(set, "com/example/demo/TieDirectTtsInitListener");
  CHECK(init != nullptr);
  if (init == nullptr) return;
  CHECK(init->super_name == "java/lang/Object");
  CHECK(init->interfaces.size() == 1);
  CHECK(init->interfaces[0] ==
        "android/speech/tts/TextToSpeech$OnInitListener");
  CHECK(init->methods.size() == 4);  // 第 4 阶段 C13：<init> + onInit +
                                     // nativeOnTtsInit + nativeOnTaskEvent
  const CarrierMethod* on_init = find_method(*init, "onInit");
  CHECK(on_init != nullptr);
  if (on_init == nullptr) return;
  CHECK(on_init->descriptor == "(I)V");
  CHECK(!on_init->calls_super);  // 接口方法无 super 实现
  CHECK(find_method(*init, "nativeOnTtsInit") != nullptr);
  // 第 4 阶段 C13：任务事件通用转发声明（TTS 双监听器各一份）。
  const CarrierMethod* init_task = find_method(*init, "nativeOnTaskEvent");
  CHECK(init_task != nullptr);
  if (init_task != nullptr) {
    CHECK(init_task->descriptor == "(JIJ)V");
    CHECK(init_task->access_flags == 0x109);
    CHECK(init_task->code.empty());
  }
  {
    Diagnostics d2;
    IrModule ir2 = make_ir({"语音朗读开始", "语音朗读完成", "语音朗读失败"});
    CarrierSet set2 = build_carriers(ir2, ir2.module_name, nullptr, d2);
    CHECK(!d2.has_errors());
    CHECK(set2.classes.size() == 2);
    const CarrierClass* prog =
        find_class(set2, "com/example/demo/TieDirectTtsProgressListener");
    CHECK(prog != nullptr);
    if (prog == nullptr) return;
    CHECK(prog->super_name ==
          "android/speech/tts/UtteranceProgressListener");
    CHECK(prog->interfaces.empty());
    CHECK(prog->methods.size() == 10);  // 第 4 阶段 C13：<init> + 4 覆写 +
                                        // 4 native + nativeOnTaskEvent
                                        // （D-INT-104：+ onStop 覆写与
                                        // nativeOnTtsStop）
    const CarrierMethod* start = find_method(*prog, "onStart");
    const CarrierMethod* done = find_method(*prog, "onDone");
    const CarrierMethod* error = find_method(*prog, "onError");
    const CarrierMethod* stop = find_method(*prog, "onStop");
    CHECK(start != nullptr && done != nullptr && error != nullptr &&
          stop != nullptr);
    if (!start || !done || !error || !stop) return;
    CHECK(start->descriptor == "(Ljava/lang/String;)V");
    // D-INT-104：onStop 是 API 26+ 的具体方法（非抽象），覆写只转
    // 发 native，不调 super、不做任务事件通用转发。
    CHECK(stop->descriptor == "(Ljava/lang/String;Z)V");
    CHECK(!stop->calls_super);
    CHECK(stop->task_event_no == 0);
    CHECK(find_method(*prog, "nativeOnTtsStop") != nullptr);
    // 抽象父类方法：无 super 实现可调（调了即 AbstractMethodError）。
    CHECK(!start->calls_super);
    CHECK(!done->calls_super);
    CHECK(!error->calls_super);
    CHECK(find_method(*prog, "nativeOnTtsStart") != nullptr);
    CHECK(find_method(*prog, "nativeOnTtsDone") != nullptr);
    CHECK(find_method(*prog, "nativeOnTtsError") != nullptr);
    // 第 4 阶段 C13：任务事件通用转发声明。
    const CarrierMethod* prog_task = find_method(*prog, "nativeOnTaskEvent");
    CHECK(prog_task != nullptr);
    if (prog_task != nullptr) {
      CHECK(prog_task->descriptor == "(JIJ)V");
      CHECK(prog_task->access_flags == 0x109);
      CHECK(prog_task->code.empty());
    }
  }
}

static void test_overlay_listener_trigger_and_shape() {
  Diagnostics diags;
  IrModule ir = make_ir({}, "com.example.demo", {"setOnTouchListener"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectOverlayListener");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(cls->super_name == "java/lang/Object");
  CHECK(cls->interfaces.size() == 1);
  CHECK(cls->interfaces[0] == "android/view/View$OnTouchListener");
  const CarrierMethod* touch = find_method(*cls, "onTouch");
  CHECK(touch != nullptr);
  if (touch == nullptr) return;
  CHECK(touch->descriptor ==
        "(Landroid/view/View;Landroid/view/MotionEvent;)Z");
  CHECK(!touch->calls_super);
  CHECK(find_method(*cls, "nativeOnOverlayTouch") != nullptr);
}

static void test_all_templates_together() {
  Diagnostics diags;
  IrModule ir = make_ir({"网页加载完毕", "网页加载进度", "语音合成就绪",
                         "语音朗读开始", "悬浮窗触摸"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 6);  // Activity + 5 模板类
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectWebViewClient") !=
        nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectWebChromeClient") !=
        nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectTtsInitListener") !=
        nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectTtsProgressListener") !=
        nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectOverlayListener") !=
        nullptr);
  // 全部模板类发射 + 校验通过（E-5 的一部分：多类同包）。
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  if (!bytes.empty()) {
    Diagnostics vdiags;
    CHECK(verify_dex_bytes(bytes, vdiags));
  }
}

// 模板转发方法体逐字节对照（与 build_forward_method 的编码规则逐
// 项手算：invoke-super 35c 的 A/G 半字节、iget-wide、invoke-static
// 35c、/range 的 AA 计数与首寄存器、move-result/return 的寄存器号）。
static void test_template_forward_code_units() {
  Diagnostics diags;
  IrModule ir = make_ir({"网页加载完毕", "网页加载失败", "网页加载进度",
                         "网页脚本弹窗", "语音合成就绪", "语音朗读开始",
                         "悬浮窗触摸"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  DexRefTables t = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* wvc =
      find_class(set, "com/example/demo/TieDirectWebViewClient");
  const CarrierClass* wcc =
      find_class(set, "com/example/demo/TieDirectWebChromeClient");
  const CarrierClass* tts =
      find_class(set, "com/example/demo/TieDirectTtsInitListener");
  const CarrierClass* prog =
      find_class(set, "com/example/demo/TieDirectTtsProgressListener");
  CHECK(wvc != nullptr && wcc != nullptr && tts != nullptr &&
        prog != nullptr);
  if (!wvc || !wcc || !tts || !prog) return;
  std::string wvc_desc = "Lcom/example/demo/TieDirectWebViewClient;";
  std::string wvc_super = "Landroid/webkit/WebViewClient;";
  std::string wcc_desc = "Lcom/example/demo/TieDirectWebChromeClient;";
  std::string wcc_super = "Landroid/webkit/WebChromeClient;";
  std::string tts_desc = "Lcom/example/demo/TieDirectTtsInitListener;";
  std::string prog_desc = "Lcom/example/demo/TieDirectTtsProgressListener;";
  std::string prog_super =
      "Landroid/speech/tts/UtteranceProgressListener;";
  // onPageFinished：invoke-super（3 参）+ iget-wide + invoke-static
  // （4 参）+ return-void。
  {
    const CarrierMethod* m = find_method(*wvc, "onPageFinished");
    CHECK(m != nullptr);
    if (m) {
      int super_idx = t.method_index(
          wvc_super, "onPageFinished",
          "(Landroid/webkit/WebView;Ljava/lang/String;)V");
      int field_idx = t.field_index(wvc_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(
          wvc_desc, "nativeOnPageFinished",
          "(JLandroid/webkit/WebView;Ljava/lang/String;)V");
      CHECK(super_idx >= 0 && field_idx >= 0 && nat_idx >= 0);
      std::vector<uint16_t> want = {
          0x306f, static_cast<uint16_t>(super_idx), 0x0432,
          0x2053, static_cast<uint16_t>(field_idx),
          0x4071, static_cast<uint16_t>(nat_idx), 0x4310,
          0x000e};
      CHECK(m->code == want);
    }
  }
  // onReceivedError：invoke-super（5 参，G=v6）+ iget-wide + 洗牌
  // （4 条 move 12x，下移一位）+ invoke-static/range（6 参，首寄 v0）。
  {
    const CarrierMethod* m = find_method(*wvc, "onReceivedError");
    CHECK(m != nullptr);
    if (m) {
      int super_idx = t.method_index(
          wvc_super, "onReceivedError",
          "(Landroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V");
      int field_idx = t.field_index(wvc_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(
          wvc_desc, "nativeOnReceivedError",
          "(JLandroid/webkit/WebView;ILjava/lang/String;Ljava/lang/String;)V");
      CHECK(super_idx >= 0 && field_idx >= 0 && nat_idx >= 0);
      std::vector<uint16_t> want = {
          0x566f, static_cast<uint16_t>(super_idx), 0x5432,
          0x2053, static_cast<uint16_t>(field_idx),
          0x3207, 0x4301, 0x5407, 0x6507,  // 洗牌：v2<-v3, v3<-v4, v4<-v5, v5<-v6
          // （对象型用 move-object 0x?07，int 用 move 0x?01）
          0x0677, static_cast<uint16_t>(nat_idx), 0x0000,
          0x000e};
      CHECK(m->code == want);
    }
  }
  // shouldOverrideUrlLoading：无 super；invoke-static + move-result v2
  // + return v2（布尔；move-result 复用已死的 this 槽 v2）。
  {
    const CarrierMethod* m =
        find_method(*wvc, "shouldOverrideUrlLoading");
    CHECK(m != nullptr);
    if (m) {
      int field_idx = t.field_index(wvc_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(
          wvc_desc, "nativeShouldOverrideUrlLoading",
          "(JLandroid/webkit/WebView;Ljava/lang/String;)Z");
      CHECK(field_idx >= 0 && nat_idx >= 0);
      std::vector<uint16_t> want = {
          0x2053, static_cast<uint16_t>(field_idx),
          0x4071, static_cast<uint16_t>(nat_idx), 0x4310,
          0x020a, 0x020f};
      CHECK(m->code == want);
    }
  }
  // onProgressChanged：invoke-super（3 参）+ iget-wide + invoke-static
  // （4 参）+ return-void。
  {
    const CarrierMethod* m = find_method(*wcc, "onProgressChanged");
    CHECK(m != nullptr);
    if (m) {
      int super_idx = t.method_index(wcc_super, "onProgressChanged",
                                     "(Landroid/webkit/WebView;I)V");
      int field_idx = t.field_index(wcc_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(wcc_desc, "nativeOnProgressChanged",
                                   "(JLandroid/webkit/WebView;I)V");
      CHECK(super_idx >= 0 && field_idx >= 0 && nat_idx >= 0);
      std::vector<uint16_t> want = {
          0x306f, static_cast<uint16_t>(super_idx), 0x0432,
          0x2053, static_cast<uint16_t>(field_idx),
          0x4071, static_cast<uint16_t>(nat_idx), 0x4310,
          0x000e};
      CHECK(m->code == want);
    }
  }
  // onJsAlert：无 super；4 参 native 走 /range；move-result v2 +
  // return v2（布尔；move-result 复用已死的 this 槽 v2）。
  {
    const CarrierMethod* m = find_method(*wcc, "onJsAlert");
    CHECK(m != nullptr);
    if (m) {
      int field_idx = t.field_index(wcc_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(
          wcc_desc, "nativeOnJsAlert",
          "(JLandroid/webkit/WebView;Ljava/lang/String;Ljava/lang/String;"
          "Landroid/webkit/JsResult;)Z");
      CHECK(field_idx >= 0 && nat_idx >= 0);
      std::vector<uint16_t> want = {
          0x2053, static_cast<uint16_t>(field_idx),
          0x3207, 0x4307, 0x5407, 0x6507,  // 洗牌：对象型全用 move-object
          0x0677, static_cast<uint16_t>(nat_idx), 0x0000,
          0x020a, 0x020f};
      CHECK(m->code == want);
    }
  }
  // onInit：invoke-static（3 参）+ 通用任务事件转发 + return-void。
  // 第 4 阶段 C13：const/16 v2, 14；const-wide/16 v3, 0；
  // invoke-static {v0,v1,v2,v3,v4} nativeOnTaskEvent。
  // D-INT-101：ins 顶到末尾——this=v5、入参=v6（registers 7、ins 2），
  // iget-wide 与既有转发须用 v5/v6，不得用 v2/v3（v2-v4 是任务转发
  // 寄存器）；旧码把 this 写死在 v2，ART 在首条指令即拒载整类。
  {
    const CarrierMethod* m = find_method(*tts, "onInit");
    CHECK(m != nullptr);
    if (m) {
      int field_idx = t.field_index(tts_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(tts_desc, "nativeOnTtsInit", "(JI)V");
      int task_idx =
          t.method_index(tts_desc, "nativeOnTaskEvent", "(JIJ)V");
      CHECK(field_idx >= 0 && nat_idx >= 0 && task_idx >= 0);
      CHECK(m->registers_size == 7);  // 2 + 任务转发 3 + ins(2)
      CHECK(m->ins_size == 2);
      CHECK(m->outs_size == 5);  // 通用转发 5 个参数寄存器
      std::vector<uint16_t> want = {
          0x5053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v5
          0x3071, static_cast<uint16_t>(nat_idx), 0x0610,  // {v0,v1,v6}
          0x0213, 0x000e,  // const/16 v2, 14
          0x0316, 0x0000,  // const-wide/16 v3, 0
          0x5471, static_cast<uint16_t>(task_idx), 0x3210,  // {v0,v1,v2,v3,v4}
          0x000e};
      CHECK(m->code == want);
    }
  }
  // onTtsStart：抽象父类，无 super；invoke-static（3 参）+ 通用任务
  // 事件转发 + return-void（事件号 15）。D-INT-101：this=v5、入参=v6。
  {
    const CarrierMethod* m = find_method(*prog, "onStart");
    CHECK(m != nullptr);
    if (m) {
      int field_idx = t.field_index(prog_desc, "mNativeHandle", "J");
      int nat_idx = t.method_index(prog_desc, "nativeOnTtsStart",
                                   "(JLjava/lang/String;)V");
      int task_idx =
          t.method_index(prog_desc, "nativeOnTaskEvent", "(JIJ)V");
      int super_idx = t.method_index(prog_super, "onStart",
                                     "(Ljava/lang/String;)V");
      CHECK(field_idx >= 0 && nat_idx >= 0 && task_idx >= 0);
      // 父类方法是抽象方法：体里不调 super，排表也不收集 super 引用
      // （calls_super=false 时 build_ref_tables 不加隐含 super 引用），
      // 故 super_idx 应为 -1。
      CHECK(super_idx < 0);
      CHECK(m->registers_size == 7);
      CHECK(m->ins_size == 2);
      CHECK(m->outs_size == 5);
      std::vector<uint16_t> want = {
          0x5053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v5
          0x3071, static_cast<uint16_t>(nat_idx), 0x0610,  // {v0,v1,v6}
          0x0213, 0x000f,  // const/16 v2, 15
          0x0316, 0x0000,  // const-wide/16 v3, 0
          0x5471, static_cast<uint16_t>(task_idx), 0x3210,  // {v0,v1,v2,v3,v4}
          0x000e};
      CHECK(m->code == want);
    }
  }
  // onTtsDone / onTtsError：与 onStart 同形，事件号分别为 16 / 17。
  {
    const CarrierMethod* done = find_method(*prog, "onDone");
    const CarrierMethod* error = find_method(*prog, "onError");
    CHECK(done != nullptr && error != nullptr);
    if (done && error) {
      int field_idx = t.field_index(prog_desc, "mNativeHandle", "J");
      int done_idx = t.method_index(prog_desc, "nativeOnTtsDone",
                                    "(JLjava/lang/String;)V");
      int error_idx = t.method_index(prog_desc, "nativeOnTtsError",
                                     "(JLjava/lang/String;)V");
      int task_idx =
          t.method_index(prog_desc, "nativeOnTaskEvent", "(JIJ)V");
      CHECK(field_idx >= 0 && done_idx >= 0 && error_idx >= 0 &&
            task_idx >= 0);
      CHECK(done->registers_size == 7 && error->registers_size == 7);
      CHECK(done->outs_size == 5 && error->outs_size == 5);
      std::vector<uint16_t> want_done = {
          0x5053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v5
          0x3071, static_cast<uint16_t>(done_idx), 0x0610,  // {v0,v1,v6}
          0x0213, 0x0010,  // const/16 v2, 16
          0x0316, 0x0000,  // const-wide/16 v3, 0
          0x5471, static_cast<uint16_t>(task_idx), 0x3210,  // {v0,v1,v2,v3,v4}
          0x000e};
      CHECK(done->code == want_done);
      std::vector<uint16_t> want_error = {
          0x5053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v5
          0x3071, static_cast<uint16_t>(error_idx), 0x0610,  // {v0,v1,v6}
          0x0213, 0x0011,  // const/16 v2, 17
          0x0316, 0x0000,  // const-wide/16 v3, 0
          0x5471, static_cast<uint16_t>(task_idx), 0x3210,  // {v0,v1,v2,v3,v4}
          0x000e};
      CHECK(error->code == want_error);
    }
  }
  // D-INT-104：onStop：无任务事件通用转发（task_event_no 0）——
  // 只有 iget-wide + invoke-static（4 参）+ return-void；this=v2、
  // 话语编号=v3、interrupted=v4（registers 5、ins 3、outs 4）。
  {
    const CarrierMethod* stop = find_method(*prog, "onStop");
    CHECK(stop != nullptr);
    if (stop) {
      int field_idx = t.field_index(prog_desc, "mNativeHandle", "J");
      int stop_idx = t.method_index(prog_desc, "nativeOnTtsStop",
                                    "(JLjava/lang/String;Z)V");
      int task_idx =
          t.method_index(prog_desc, "nativeOnTaskEvent", "(JIJ)V");
      int super_idx = t.method_index(prog_super, "onStop",
                                     "(Ljava/lang/String;Z)V");
      CHECK(field_idx >= 0 && stop_idx >= 0 && task_idx >= 0);
      // 父类方法是具体方法（非抽象），但 calls_super=false，故体里
      // 不调 super、排表也不收集 super 引用，super_idx 应为 -1。
      CHECK(super_idx < 0);
      CHECK(stop->registers_size == 5);
      CHECK(stop->ins_size == 3);
      CHECK(stop->outs_size == 4);
      CHECK(stop->task_event_no == 0);
      std::vector<uint16_t> want_stop = {
          0x2053, static_cast<uint16_t>(field_idx),  // iget-wide v0, v2
          0x4071, static_cast<uint16_t>(stop_idx), 0x4310,  // {v0,v1,v3,v4}
          0x000e};
      CHECK(stop->code == want_stop);
    }
  }
}

// ---- JS 接口类（设计 §4.3） ----

static IrFunction make_js_fn(const std::string& class_name,
                             const std::string& name, IrType ret,
                             const std::vector<IrType>& params) {
  IrFunction fn;
  fn.qualified_name = class_name + "." + name;
  fn.class_name = class_name;
  fn.is_js_interface = true;
  fn.signature.name = name;
  fn.signature.qualified_name = fn.qualified_name;
  fn.signature.return_type = ret;
  fn.signature.has_this = true;
  fn.signature.this_type = class_type(class_name);
  fn.signature.params = params;
  fn.params = {IrParam{"本对象", class_type(class_name), 0}};
  for (size_t i = 0; i < params.size(); ++i) {
    fn.params.push_back(
        IrParam{"参数" + std::to_string(i), params[i],
                static_cast<uint32_t>(i + 1)});
  }
  fn.range = make_range(0, 30, 1);
  return fn;
}

static IrModule make_js_ir() {
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"桥.t"};
  IrFunction greet = make_js_fn("示例.桥接.JsBridge", "问候", text_type(),
                                {text_type()});
  IrFunction add = make_js_fn("示例.桥接.JsBridge", "加法", i32_type(),
                              {i32_type(), i32_type()});
  IrFunction plain;  // 未标注的方法：不进 JS 类。
  plain.qualified_name = "示例.桥接.JsBridge.内部";
  plain.class_name = "示例.桥接.JsBridge";
  plain.signature.name = "内部";
  plain.signature.qualified_name = plain.qualified_name;
  plain.signature.return_type = void_type();
  plain.signature.has_this = true;
  plain.signature.this_type = class_type("示例.桥接.JsBridge");
  plain.params = {IrParam{"本对象", class_type("示例.桥接.JsBridge"), 0}};
  plain.range = make_range(0, 31, 1);
  ir.functions = {greet, add, plain};
  return ir;
}

// 第 3 段 W11：仅含 JS 接口方法的模块。JS 类同样须隐含 Activity 锚点
// （W5 规则“任一载体类都须 TieDirectActivity 作锚点”；修前 JS 不进
// want_activity，DEX 只有 JS 类，打包自验 MFT-341；W11 测试暴露）。
static void test_js_interface_only_implies_activity() {
  Diagnostics diags;
  IrModule ir = make_js_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "com/example/demo/JsBridge") != nullptr);
}

// 第 3 段 W11：组合形态——JS 接口 + @code 持有者同时触发时，
// DEX 含 3 类（Activity 锚点 + JsBridge + $Code 持有者），两触发
// 源都不丢锚点（W11 修的 build_carriers 组合口径）。
static void test_js_and_code_holder_implies_activity() {
  Diagnostics diags;
  IrModule ir = make_js_ir();
  IrModule code_ir = make_code_holder_ir();
  ir.code_holders = code_ir.code_holders;
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 3);
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "com/example/demo/JsBridge") != nullptr);
  CHECK(find_class(set, "示例/主窗口$Code") != nullptr);
}

static void test_js_interface_class_shape() {
  Diagnostics diags;
  IrModule ir = make_js_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  // 第 3 段 W11：JS 类隐含 Activity 锚点（W5 规则“任一载体类都须
  // TieDirectActivity 作锚点”；旧断言“JS 类不隐含 Activity”混淆了
  // “JS 实例不需 Activity”与“DEX 不需 Activity 类”——DEX 一旦存在，
  // 清单即声明 TieDirectActivity 为主活动，缺之打包自验 MFT-341）。
  CHECK(set.classes.size() == 2);
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  const CarrierClass* cls = find_class(set, "com/example/demo/JsBridge");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(cls->super_name == "java/lang/Object");
  CHECK(cls->is_js_interface_class);
  CHECK(cls->methods.size() == 5);  // <init>(J)V + 2 转发 + 2 native
  const CarrierMethod* init = find_method(*cls, "<init>");
  CHECK(init != nullptr);
  if (init) {
    CHECK(init->descriptor == "(J)V");
    CHECK(init->access_flags == 0x10001);
  }
  const CarrierMethod* greet = find_method(*cls, "问候");
  const CarrierMethod* add = find_method(*cls, "加法");
  CHECK(greet != nullptr && add != nullptr);
  CHECK(find_method(*cls, "内部") == nullptr);  // 未标注不暴露
  if (!greet || !add) return;
  CHECK(greet->descriptor == "(Ljava/lang/String;)Ljava/lang/String;");
  CHECK(greet->annotations.size() == 1);
  CHECK(greet->annotations[0].type_desc ==
        "Landroid/webkit/JavascriptInterface;");
  CHECK(greet->annotations[0].visibility == 1);
  CHECK(greet->forward_native_name == "nativeJs_问候");
  CHECK(greet->forward_native_descriptor ==
        "(JLjava/lang/String;)Ljava/lang/String;");
  CHECK(add->descriptor == "(II)I");
  CHECK(add->forward_native_name == "nativeJs_加法");
  CHECK(find_method(*cls, "nativeJs_问候") != nullptr);
  CHECK(find_method(*cls, "nativeJs_加法") != nullptr);
  // 发射 + 校验：注解进 DEX（E-1），类/方法形态合法。
  std::vector<uint8_t> bytes = emit_dex_bytes(set, nullptr, diags);
  CHECK(!diags.has_errors());
  CHECK(!bytes.empty());
  if (!bytes.empty()) {
    Diagnostics vdiags;
    CHECK(verify_dex_bytes(bytes, vdiags));
  }
}

static void test_js_interface_init_code_units() {
  Diagnostics diags;
  IrModule ir = make_js_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  DexRefTables t = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls = find_class(set, "com/example/demo/JsBridge");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  const CarrierMethod* init = find_method(*cls, "<init>");
  CHECK(init != nullptr);
  if (!init) return;
  // <init>(J)V：this=v0、handle=v1-v2；invoke-direct {v0} + iput-wide
  // v1, v0 + return-void。
  std::string desc = "Lcom/example/demo/JsBridge;";
  int super_init = t.method_index("Ljava/lang/Object;", "<init>", "()V");
  int field_idx = t.field_index(desc, "mNativeHandle", "J");
  CHECK(super_init >= 0 && field_idx >= 0);
  std::vector<uint16_t> want = {
      0x1070, static_cast<uint16_t>(super_init), 0x0000,
      0x015a, static_cast<uint16_t>(field_idx),
      0x000e};
  CHECK(init->code == want);
  CHECK(init->registers_size == 3);
  CHECK(init->ins_size == 3);
}

static void test_js_interface_bad_return_type_td_d_116() {
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"桥.t"};
  // 对象返回值：WebView 只接受 Java 基本类型/String/void。
  IrFunction bad = make_js_fn("示例.桥接.JsBridge", "取对象",
                              class_type("示例.桥接.结果"), {});
  ir.functions = {bad};
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-116");
  CHECK(set.classes.empty());
}

static void test_js_interface_bad_param_type_td_d_116() {
  Diagnostics diags;
  IrModule ir;
  ir.module_name = "com.example.demo";
  ir.files = {"桥.t"};
  // 数组参数：同上，不许。
  IrType arr;
  arr.kind = IrTypeKind::Array;
  arr.element = std::make_shared<IrType>(i32_type());
  IrFunction bad = make_js_fn("示例.桥接.JsBridge", "取数组", void_type(),
                              {arr});
  ir.functions = {bad};
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-116");
  CHECK(set.classes.empty());
}

// ---- 平台校验（设计 §4.2 / §11 R9） ----

static ParsedMethod parsed_method(const std::string& name,
                                  const std::string& descriptor) {
  ParsedMethod m;
  m.name = name;
  m.descriptor = descriptor;
  return m;
}

static void add_platform_class(BindingTable& t, const std::string& binary,
                               const std::string& super,
                               const std::vector<std::string>& ifaces,
                               const std::vector<ParsedMethod>& methods) {
  Diagnostics d;
  BindingOptions opts;
  ParsedClass pc;
  pc.binary_name = binary;
  pc.super_name = super;
  pc.interfaces = ifaces;
  pc.access_flags = 0x0021;
  pc.major = 52;
  pc.methods = methods;
  pc.sha256 = "test-platform-" + binary;
  SourceRef src;
  src.package_path = "test.jar";
  src.entry_path = binary + ".class";
  src.major = 52;
  t.AddParsedClass(pc, src, opts, d);
}

// S4-DBG：往绑定表里加平台接口类 android/view/SurfaceHolder$Callback
// （三 surface 回调）。与 make_platform_bindings 里直加的形态同款
// （PUBLIC|INTERFACE 0x0201）；平台核对按接口查三个回调，表里须
// 有，否则整类被擦除（与 OnClickListener/FrameCallback 同款）。
static void add_platform_iface_dbg_surface_holder(BindingTable& t) {
  Diagnostics d;
  BindingOptions opts;
  ParsedClass pc;
  pc.super_name = "java/lang/Object";
  pc.access_flags = 0x0201;  // PUBLIC|INTERFACE
  pc.major = 52;
  pc.sha256 = "test-platform-iface-dbg-surface";
  SourceRef src;
  src.package_path = "test.jar";
  src.major = 52;
  pc.binary_name = "android/view/SurfaceHolder$Callback";
  pc.methods = {parsed_method("surfaceCreated",
                              "(Landroid/view/SurfaceHolder;)V"),
                parsed_method("surfaceChanged",
                              "(Landroid/view/SurfaceHolder;III)V"),
                parsed_method("surfaceDestroyed",
                              "(Landroid/view/SurfaceHolder;)V")};
  src.entry_path = pc.binary_name + ".class";
  t.AddParsedClass(pc, src, opts, d);
}

// S4-DBG：往绑定表里加另两个 debug 接口（OnClickListener +
// FrameCallback）。两载体共用 debug 块后原生载体也实现三接口，
// 自建 partial 表须三者齐全，否则首错是 TD-D-111（接口不在表）、
// 载体被擦除，BND-134/TD-D-117 的核对走不到。
static void add_platform_ifaces_dbg_click_frame(BindingTable& t) {
  Diagnostics d;
  BindingOptions opts;
  ParsedClass pc;
  pc.super_name = "java/lang/Object";
  pc.access_flags = 0x0201;  // PUBLIC|INTERFACE
  pc.major = 52;
  SourceRef src;
  src.package_path = "test.jar";
  src.major = 52;
  pc.binary_name = "android/view/View$OnClickListener";
  pc.methods = {parsed_method("onClick", "(Landroid/view/View;)V")};
  pc.sha256 = "test-platform-iface-dbg-click";
  src.entry_path = pc.binary_name + ".class";
  t.AddParsedClass(pc, src, opts, d);
  pc.binary_name = "android/view/Choreographer$FrameCallback";
  pc.methods = {parsed_method("doFrame", "(J)V")};
  pc.sha256 = "test-platform-iface-dbg-frame";
  src.entry_path = pc.binary_name + ".class";
  t.AddParsedClass(pc, src, opts, d);
}

// 最小平台表：Object + Activity 链 + WebViewClient/WebChromeClient +
// TTS 双类 + 监听器接口 + JavascriptInterface 注解类。接口类用
// access_flags 0x0201（PUBLIC|INTERFACE）单独加（add_platform_class
// 只发普通类 0x0021）。
static BindingTable make_platform_bindings() {
  BindingTable t;
  add_platform_class(t, "java/lang/Object", "", {}, {parsed_method("<init>", "()V")});
  add_platform_class(t, "android/app/Activity", "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      // S4-CF-N2 (a)：原生载体 onCreate 包装是 public
                      // 覆写，平台核对须在表里找得到（与真 android.jar
                      // 一致），否则整类被擦除。
                      parsed_method("onCreate", "(Landroid/os/Bundle;)V"),
                      // S4-CF-N4 (b)：原生载体亦有 dispatch 覆写，
                      // 平台核对经 NativeActivity → Activity 链找
                      // 它们（真 android.jar 的 Activity 即有此二法，
                      // test_platform_verification_skips_td_renamed
                      // 的表亦然）；缺失则整类被 BND-134 擦除。
                      parsed_method("dispatchTouchEvent",
                                    "(Landroid/view/MotionEvent;)Z"),
                      parsed_method("dispatchKeyEvent",
                                    "(Landroid/view/KeyEvent;)Z"),
                      parsed_method("onRequestPermissionsResult",
                                    "(I[Ljava/lang/String;[I)V"),
                      parsed_method("onActivityResult",
                                    "(IILandroid/content/Intent;)V")});
  add_platform_class(t, "android/app/NativeActivity", "android/app/Activity",
                     {}, {parsed_method("<init>", "()V")});
  add_platform_class(t, "android/content/BroadcastReceiver",
                     "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onReceive",
                                    "(Landroid/content/Context;"
                                    "Landroid/content/Intent;)V")});
  add_platform_class(t, "android/webkit/WebViewClient", "java/lang/Object",
                     {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onPageFinished",
                                    "(Landroid/webkit/WebView;"
                                    "Ljava/lang/String;)V"),
                      parsed_method("onReceivedError",
                                    "(Landroid/webkit/WebView;I"
                                    "Ljava/lang/String;Ljava/lang/String;)V"),
                      parsed_method("shouldOverrideUrlLoading",
                                    "(Landroid/webkit/WebView;"
                                    "Ljava/lang/String;)Z")});
  add_platform_class(t, "android/webkit/WebChromeClient", "java/lang/Object",
                     {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onProgressChanged",
                                    "(Landroid/webkit/WebView;I)V"),
                      parsed_method("onJsAlert",
                                    "(Landroid/webkit/WebView;"
                                    "Ljava/lang/String;Ljava/lang/String;"
                                    "Landroid/webkit/JsResult;)Z"),
                      parsed_method("onJsConfirm",
                                    "(Landroid/webkit/WebView;"
                                    "Ljava/lang/String;Ljava/lang/String;"
                                    "Landroid/webkit/JsResult;)Z")});
  {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.binary_name = "android/speech/tts/TextToSpeech$OnInitListener";
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0201;
    pc.major = 52;
    pc.methods = {parsed_method("onInit", "(I)V")};
    pc.sha256 = "test-platform-iface";
    SourceRef src;
    src.package_path = "test.jar";
    src.entry_path = "android/speech/tts/TextToSpeech$OnInitListener.class";
    src.major = 52;
    t.AddParsedClass(pc, src, opts, d);
  }
  add_platform_class(t, "android/speech/tts/UtteranceProgressListener",
                     "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onStart", "(Ljava/lang/String;)V"),
                      parsed_method("onDone", "(Ljava/lang/String;)V"),
                      parsed_method("onError", "(Ljava/lang/String;)V"),
                      // D-INT-104：onStop 是 API 26+ 的具体方法
                      // （(Ljava/lang/String;Z)V，与 android.jar 一致）。
                      parsed_method("onStop",
                                    "(Ljava/lang/String;Z)V")});
  {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.binary_name = "android/view/View$OnTouchListener";
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0201;
    pc.major = 52;
    pc.methods = {parsed_method(
        "onTouch", "(Landroid/view/View;Landroid/view/MotionEvent;)Z")};
    pc.sha256 = "test-platform-iface2";
    SourceRef src;
    src.package_path = "test.jar";
    src.entry_path = "android/view/View$OnTouchListener.class";
    src.major = 52;
    t.AddParsedClass(pc, src, opts, d);
  }
  // D-INT-99：debug 标识两接口（点按/帧回调）。S4-DBG：再加第三
  // 接口 SurfaceHolder$Callback（三 surface 回调）。载体实现它们，
  // 平台核对须在表里找得到，否则整类被擦除（insets 接口已随
  // D-INT-99 一并去掉）。
  {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0201;  // PUBLIC|INTERFACE
    pc.major = 52;
    pc.sha256 = "test-platform-iface-dbg";
    SourceRef src;
    src.package_path = "test.jar";
    src.major = 52;
    pc.binary_name = "android/view/View$OnClickListener";
    pc.methods = {parsed_method("onClick", "(Landroid/view/View;)V")};
    src.entry_path = pc.binary_name + ".class";
    t.AddParsedClass(pc, src, opts, d);
    pc.binary_name = "android/view/Choreographer$FrameCallback";
    pc.methods = {parsed_method("doFrame", "(J)V")};
    src.entry_path = pc.binary_name + ".class";
    t.AddParsedClass(pc, src, opts, d);
    // S4-DBG：第三 debug 接口（SurfaceHolder$Callback 三回调）。
    pc.binary_name = "android/view/SurfaceHolder$Callback";
    pc.methods = {parsed_method("surfaceCreated",
                                "(Landroid/view/SurfaceHolder;)V"),
                  parsed_method("surfaceChanged",
                                "(Landroid/view/SurfaceHolder;III)V"),
                  parsed_method("surfaceDestroyed",
                                "(Landroid/view/SurfaceHolder;)V")};
    src.entry_path = pc.binary_name + ".class";
    t.AddParsedClass(pc, src, opts, d);
  }
  // D-75 H4：UI 恢复唤醒——Activity 载体实现 java/lang/Runnable，
  // run() 由 verify_carrier_platform 按接口查到，表里须有
  // run()V，否则整类被擦除（与上两 debug 接口同款）。
  {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0201;  // PUBLIC|INTERFACE
    pc.major = 52;
    pc.sha256 = "test-platform-iface-d75";
    SourceRef src;
    src.package_path = "test.jar";
    src.major = 52;
    pc.binary_name = "java/lang/Runnable";
    pc.methods = {parsed_method("run", "()V")};
    src.entry_path = pc.binary_name + ".class";
    t.AddParsedClass(pc, src, opts, d);
  }
  add_platform_class(t, "android/webkit/JavascriptInterface",
                     "java/lang/Object", {},
                     {parsed_method("<init>", "()V")});
  return t;
}

static void test_platform_verification_all_present() {
  Diagnostics diags;
  IrModule ir = make_ir({"网页加载完毕", "网页加载进度", "语音合成就绪",
                         "语音朗读开始", "悬浮窗触摸", "获得广播"});
  BindingTable bindings = make_platform_bindings();
  CarrierSet set = build_carriers(ir, ir.module_name, &bindings, diags);
  CHECK(!diags.has_errors());
  // Activity + Receiver + 5 模板类全部通过平台校验。
  CHECK(set.classes.size() == 7);
}

static void test_platform_missing_method_bnd_134_skips_class() {
  Diagnostics diags;
  IrModule ir = make_ir({"网页加载完毕"});
  // 删掉 WebViewClient.onPageFinished：该行缺失 → 一个 BND-134，
  // WebViewClient 整类跳过，Activity 留下。
  BindingTable partial;
  add_platform_class(partial, "java/lang/Object", "", {},
                     {parsed_method("<init>", "()V")});
  add_platform_class(partial, "android/app/Activity", "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onCreate", "(Landroid/os/Bundle;)V"),
                      // S4-CF-N4 (b)：原生载体 dispatch 覆写须经链
                      // 在 Activity 表里找得到（见 make_platform_bindings）。
                      parsed_method("dispatchTouchEvent",
                                    "(Landroid/view/MotionEvent;)Z"),
                      parsed_method("dispatchKeyEvent",
                                    "(Landroid/view/KeyEvent;)Z"),
                      parsed_method("onRequestPermissionsResult",
                                    "(I[Ljava/lang/String;[I)V"),
                      parsed_method("onActivityResult",
                                    "(IILandroid/content/Intent;)V")});
  add_platform_class(partial, "android/app/NativeActivity",
                     "android/app/Activity", {},
                     {parsed_method("<init>", "()V")});
  // S4-DBG：Activity 载体实现 SurfaceHolder$Callback，表里须有，
  // 否则 Activity 整类被擦除（与 BND-134 的 WebViewClient 跳过无关）。
  add_platform_iface_dbg_surface_holder(partial);
  add_platform_ifaces_dbg_click_frame(partial);
  add_platform_class(partial, "android/webkit/WebViewClient",
                     "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      // onPageFinished 缺失
                      parsed_method("onReceivedError",
                                    "(Landroid/webkit/WebView;I"
                                    "Ljava/lang/String;Ljava/lang/String;)V"),
                      parsed_method("shouldOverrideUrlLoading",
                                    "(Landroid/webkit/WebView;"
                                    "Ljava/lang/String;)Z")});
  CarrierSet set = build_carriers(ir, ir.module_name, &partial, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "BND-134");
  CHECK(set.classes.size() == 1);  // 只剩 Activity
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectWebViewClient") ==
        nullptr);
}

static void test_platform_signature_mismatch_td_d_117() {
  Diagnostics diags;
  IrModule ir = make_ir({"语音合成就绪"});
  // TTS init 接口的 onInit 改成 (J)V：名在、描述符不符 → TD-D-117，
  // 类整类跳过。
  BindingTable wrong;
  add_platform_class(wrong, "java/lang/Object", "", {},
                     {parsed_method("<init>", "()V")});
  add_platform_class(wrong, "android/app/Activity", "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onCreate", "(Landroid/os/Bundle;)V"),
                      // S4-CF-N4 (b)：原生载体 dispatch 覆写须经链
                      // 在 Activity 表里找得到（见 make_platform_bindings）。
                      parsed_method("dispatchTouchEvent",
                                    "(Landroid/view/MotionEvent;)Z"),
                      parsed_method("dispatchKeyEvent",
                                    "(Landroid/view/KeyEvent;)Z"),
                      parsed_method("onRequestPermissionsResult",
                                    "(I[Ljava/lang/String;[I)V"),
                      parsed_method("onActivityResult",
                                    "(IILandroid/content/Intent;)V")});
  add_platform_class(wrong, "android/app/NativeActivity",
                     "android/app/Activity", {},
                     {parsed_method("<init>", "()V")});
  // S4-DBG：同上（Activity 须留下，只 TTS 监听器跳过）。
  add_platform_iface_dbg_surface_holder(wrong);
  add_platform_ifaces_dbg_click_frame(wrong);
  add_platform_class(wrong, "android/speech/tts/TextToSpeech$OnInitListener",
                     "java/lang/Object", {},
                     {parsed_method("onInit", "(J)V")});
  CarrierSet set = build_carriers(ir, ir.module_name, &wrong, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-117");
  CHECK(set.classes.size() == 1);  // 只剩 Activity
  CHECK(find_class(set, "com/example/demo/TieDirectTtsInitListener") ==
        nullptr);
}

static void test_platform_missing_super_td_d_111() {
  Diagnostics diags;
  IrModule ir = make_ir({"悬浮窗触摸"});
  BindingTable bindings;
  add_platform_class(bindings, "java/lang/Object", "", {},
                     {parsed_method("<init>", "()V")});
  add_platform_class(bindings, "android/app/Activity", "java/lang/Object",
                     {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onCreate", "(Landroid/os/Bundle;)V"),
                      // S4-CF-N4 (b)：原生载体 dispatch 覆写须经链
                      // 在 Activity 表里找得到（见 make_platform_bindings）。
                      parsed_method("dispatchTouchEvent",
                                    "(Landroid/view/MotionEvent;)Z"),
                      parsed_method("dispatchKeyEvent",
                                    "(Landroid/view/KeyEvent;)Z"),
                      parsed_method("onRequestPermissionsResult",
                                    "(I[Ljava/lang/String;[I)V"),
                      parsed_method("onActivityResult",
                                    "(IILandroid/content/Intent;)V")});
  add_platform_class(bindings, "android/app/NativeActivity",
                     "android/app/Activity", {},
                     {parsed_method("<init>", "()V")});
  // S4-DBG：Activity 载体实现 SurfaceHolder$Callback，表里须有，
  // 否则 Activity 也被擦除、classes.size() 不再是 1。
  add_platform_iface_dbg_surface_holder(bindings);
  add_platform_ifaces_dbg_click_frame(bindings);
  // View$OnTouchListener 接口不在表里 → TD-D-111，类整类跳过。
  CarrierSet set = build_carriers(ir, ir.module_name, &bindings, diags);
  CHECK(diags.has_errors());
  CHECK(diags.first_error().code == "TD-D-111");
  CHECK(set.classes.size() == 1);
  CHECK(find_class(set, "com/example/demo/TieDirectOverlayListener") ==
        nullptr);
}

// 平台校验只在加载了平台 android.jar 时适用：绑定表无
// java/lang/Object（无 jar 的构建，如 permission-demo）时跳过校验，
// 不报 TD-D-111（W5 全量回归：空表曾把每个载体类都挡住）。
static void test_platform_no_jar_skips_verification() {
  Diagnostics diags;
  IrModule ir = make_ir({"网页加载完毕"});
  BindingTable empty;  // 无类、无平台锚点
  CarrierSet set = build_carriers(ir, ir.module_name, &empty, diags);
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 2);  // Activity + WebViewClient 照常建出
  CHECK(find_class(set, "com/example/demo/TieDirectActivity") != nullptr);
  CHECK(find_class(set, "com/example/demo/TieDirectWebViewClient") !=
        nullptr);
}

static void test_carrier_alloc_trigger() {
  // Stage 3 (W10): `new <pkg>.TieDirectXxx()` in user code must emit
  // the carrier class even with no event subscription and no binding
  // call -- otherwise the DEX references a class that does not exist
  // (NoClassDefFoundError at runtime). The trigger scans Alloc
  // instructions in functions, $code holders and synthetic classes.
  auto with_alloc = [](const std::string& class_name) {
    IrModule ir = make_ir({});
    IrFunction fn;
    fn.qualified_name = "活动.窗口.创建完毕";
    fn.range = make_range(0, 42, 1);
    IrBasicBlock bb;
    bb.id = 0;
    IrInstruction alloc;
    alloc.op = IrOp::Alloc;
    alloc.class_name = class_name;
    alloc.range = make_range(0, 42, 1);
    bb.instructions.push_back(alloc);
    fn.blocks.push_back(bb);
    ir.functions.push_back(fn);
    return ir;
  };
  {
    Diagnostics diags;
    IrModule ir = with_alloc("com.example.demo.TieDirectWebViewClient");
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(find_class(set, "com/example/demo/TieDirectWebViewClient") !=
          nullptr);
  }
  {
    Diagnostics diags;
    IrModule ir = with_alloc("com.example.demo.TieDirectOverlayListener");
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(find_class(set, "com/example/demo/TieDirectOverlayListener") !=
          nullptr);
  }
  {
    // Alloc in a $code holder method triggers too.
    Diagnostics diags;
    IrModule ir = make_ir({});
    IrCodeHolder holder;
    holder.qualified_name = "示例.主窗口$Code";
    IrFunction fn;
    fn.qualified_name = "示例.主窗口$Code.$code$0";
    fn.range = make_range(0, 42, 1);
    IrBasicBlock bb;
    bb.id = 0;
    IrInstruction alloc;
    alloc.op = IrOp::Alloc;
    alloc.class_name = "com.example.demo.TieDirectTtsInitListener";
    alloc.range = make_range(0, 42, 1);
    bb.instructions.push_back(alloc);
    fn.blocks.push_back(bb);
    holder.methods.push_back(fn);
    ir.code_holders.push_back(holder);
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(find_class(set, "com/example/demo/TieDirectTtsInitListener") !=
          nullptr);
  }
  {
    // Alloc of an unrelated class triggers nothing.
    Diagnostics diags;
    IrModule ir = with_alloc("java.util.ArrayList");
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(set.classes.empty());
  }
}

static const DexRefFixup* find_fixup(const CarrierMethod& m,
                                      uint32_t code_offset) {
  for (const DexRefFixup& f : m.ref_fixups)
    if (f.code_offset == code_offset) return &f;
  return nullptr;
}

// D-INT-80：Activity 载体（--carrier activity）：父类、native 声明、
// 包装方法体形态（无用户覆写时包装体调 super）。
static void test_activity_carrier_super_and_wrappers() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "webviewdemo");
  CHECK(!diags.has_errors());
  CHECK(set.classes.size() == 1);
  const CarrierClass& cls = set.classes[0];
  CHECK(cls.binary_name == "com/example/demo/TieDirectActivity");
  CHECK(cls.super_name == "android/app/Activity");
  // <init> + onRequestPermissionsResult + onActivityResult +
  // 2 旧 native + 5 新 native + 1 任务事件 native（第 4 阶段 C13）+
  // 5 包装 + 1 setup 方法 + 5 debug 方法
  // （onClick/doFrame/3 surface 回调）+ 7 debug native
  // （S4-DBG）+ 1 唤醒 native（nativeOnUiResume）+ 1 run 方法
  // （D-75 H4）= 31（S4-DBG：22 → 31，-1 dismissDebugDialogs
  // -1 addDebugBadge +1 setupDebugSurface +3 surface 回调
  // +7 native 声明；D-INT-95/97/99 的 Dialog 版已废弃；D-INT-115：31 → 32（+ 1 dispatch 探针 native 声明）；S4-SF：32 → 28（− 7 旧 debug native + 1 nativeOnDebugLog + 2 绘制方法）。
  CHECK(cls.methods.size() == 28);
  const CarrierMethod* nat_create = find_method(cls, "nativeOnActivityCreate");
  const CarrierMethod* nat_start = find_method(cls, "nativeOnStart");
  const CarrierMethod* nat_destroy = find_method(cls, "nativeOnDestroy");
  const CarrierMethod* nat_touch = find_method(cls, "nativeOnTouchEvent");
  const CarrierMethod* nat_key = find_method(cls, "nativeOnKeyEvent");
  CHECK(nat_create != nullptr && nat_start != nullptr &&
        nat_destroy != nullptr && nat_touch != nullptr && nat_key != nullptr);
  if (!nat_create || !nat_start || !nat_destroy || !nat_touch || !nat_key)
    return;
  CHECK(nat_create->descriptor == "(Landroid/app/Activity;)V");
  CHECK(nat_create->access_flags == 0x109);  // PUBLIC|STATIC|NATIVE
  CHECK(nat_create->code.empty());
  CHECK(nat_start->descriptor == "(J)V");
  CHECK(nat_start->access_flags == 0x109);
  CHECK(nat_start->code.empty());
  CHECK(nat_destroy->descriptor == "(Landroid/app/Activity;)V");
  CHECK(nat_destroy->access_flags == 0x109);
  CHECK(nat_destroy->code.empty());
  CHECK(nat_touch->descriptor == "(JLandroid/view/MotionEvent;)Z");
  CHECK(nat_touch->access_flags == 0x109);
  CHECK(nat_touch->code.empty());
  CHECK(nat_key->descriptor == "(JLandroid/view/KeyEvent;)Z");
  CHECK(nat_key->access_flags == 0x109);
  CHECK(nat_key->code.empty());
  // onCreate 包装（无用户体 → 调 super）：const-string v0；
  // invoke-static {v0} loadLibrary；invoke-static {v1}
  // nativeOnActivityCreate；invoke-super {v1,v2} onCreate；
  // invoke-direct {v1} setupDebugSurface（S4-DBG：D-INT-95 的
  // addDebugBadge 改名；D-INT-96 改 invoke-direct：私有方法不得用
  // invoke-virtual）；return-void。
  const CarrierMethod* on_create = find_method(cls, "onCreate");
  CHECK(on_create != nullptr);
  if (on_create != nullptr) {
    CHECK(on_create->descriptor == "(Landroid/os/Bundle;)V");
    CHECK(on_create->access_flags == 0x1);
    CHECK(on_create->registers_size == 3);
    CHECK(on_create->ins_size == 2);
    CHECK(on_create->outs_size == 2);
    CHECK(on_create->code.size() == 15);
    if (on_create->code.size() == 15) {
      CHECK(on_create->code[0] == 0x001a);  // const-string v0
      CHECK(on_create->code[2] == 0x1071);  // invoke-static {v0}
      CHECK(on_create->code[5] == 0x1071);  // invoke-static {v1}
      CHECK(on_create->code[8] == 0x206f);  // invoke-super {v1,v2}
      CHECK(on_create->code[10] == 0x0021);  // unit2 {v1,v2}
      CHECK(on_create->code[11] == 0x1070);  // invoke-direct {v1} setupDebugSurface（S4-DBG；D-INT-96）
      CHECK(on_create->code[13] == 0x0001);  // unit2 {v1}
      CHECK(on_create->code[14] == 0x000e);  // return-void
    }
    CHECK(on_create->ref_fixups.size() == 5);
    const DexRefFixup* f_str = find_fixup(*on_create, 1);
    const DexRefFixup* f_lib = find_fixup(*on_create, 3);
    const DexRefFixup* f_nat = find_fixup(*on_create, 6);
    const DexRefFixup* f_sup = find_fixup(*on_create, 9);
    const DexRefFixup* f_badge = find_fixup(*on_create, 12);
    CHECK(f_str != nullptr && f_str->kind == DexRefFixup::Kind::String &&
          f_str->value == "webviewdemo");
    CHECK(f_lib != nullptr && f_lib->kind == DexRefFixup::Kind::Method &&
          f_lib->class_desc == "Ljava/lang/System;" &&
          f_lib->name == "loadLibrary" &&
          f_lib->proto == "(Ljava/lang/String;)V");
    CHECK(f_nat != nullptr && f_nat->kind == DexRefFixup::Kind::Method &&
          f_nat->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_nat->name == "nativeOnActivityCreate" &&
          f_nat->proto == "(Landroid/app/Activity;)V");
    CHECK(f_sup != nullptr && f_sup->kind == DexRefFixup::Kind::Method &&
          f_sup->class_desc == "Landroid/app/Activity;" &&
          f_sup->name == "onCreate" &&
          f_sup->proto == "(Landroid/os/Bundle;)V");
    CHECK(f_badge != nullptr && f_badge->kind == DexRefFixup::Kind::Method &&
          f_badge->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_badge->name == "setupDebugSurface" && f_badge->proto == "()V");
  }
  // S4-DBG：setupDebugSurface 取代 addDebugBadge（Dialog 版 1056
  // 码元已废弃）：建缎带/面板两块 SurfaceView（86×86dp +
  // 288×208dp），加进 decor view，setZOrderOnTop(true) +
  // PixelFormat.TRANSLUCENT，挂 SurfaceHolder 回调 + onClick +
  // doFrame。S4-SF：不再调 nativeOnDebugSetup /
  // nativeOnDebugIsExpanded（初态恒收起，展开标志回 DEX 字段
  // __td_dbg_expanded）；读 scaledDensity 与窗口宽高存字段；
  // 建 8 支 Paint 存字段（Typeface.DEFAULT / DEFAULT_BOLD，
  // 文字 sp × scaledDensity）；面板初态 GONE。
  // D-INT-115：缎带框中心对准 (W-30dp, 30dp)——translation
  // (+13dp, -13dp)，框 [W-73, W+13]×[-13, 73]；native 在框内正中
  // (43dp, 43dp) 画带子与文字。D-INT-114 的状态栏高读法
  // （getIdentifier + getDimensionPixelSize）已废：它只移动整个
  // 框子，框内中心仍在 (34dp, 8dp)，带顶与文字 "DE" 照样画出
  // surface 外被裁。
  const CarrierMethod* badge = find_method(cls, "setupDebugSurface");
  CHECK(badge != nullptr);
  if (badge != nullptr) {
    CHECK(badge->descriptor == "()V");
    CHECK(badge->access_flags == 0x2);  // PRIVATE
    CHECK(badge->registers_size == 16);
    CHECK(badge->ins_size == 1);
    CHECK(badge->outs_size == 5);
    CHECK(badge->code.size() == 382);  // 面板 LayoutParams 补 16dp
    // 右/下 margin：dp_px 5 码元 + 2 × iput 4 码元（+9）。
    if (badge->code.size() == 382) {
      CHECK(badge->code[0] == 0x106e);   // invoke-virtual {v15} getResources
      CHECK(badge->code[3] == 0x040c);   // move-result-object v4
      CHECK(badge->code[8] == 0x4552);   // iget v5, v4 density
      CHECK(badge->code[16] == 0x4c52);  // iget v12, v4 scaledDensity（S4-SF）
      CHECK(badge->code[24] == 0x106e);  // invoke-virtual {v15} getWindow
      CHECK(badge->code[28] == 0x106e);  // invoke-virtual {v3} getDecorView
      CHECK(badge->code[32] == 0x031f);  // check-cast v3, ViewGroup（getDecorView 声明返 View）
      CHECK(badge->code[34] == 0x0922);  // new-instance v9, SurfaceView（缎带）
      CHECK(badge->code[36] == 0x2070);  // invoke-direct {v9,v15} <init>
      CHECK(badge->code[40] == 0x206e);  // invoke-virtual setZOrderOnTop
      CHECK(badge->code[43] == 0x106e);  // invoke-virtual {v9} getHolder（D-INT-113：先 getHolder）
      CHECK(badge->code[48] == 0x2072);  // invoke-interface {v0,v2} setFormat（SurfaceHolder，D-INT-113）
      CHECK(badge->code[51] == 0x2072);  // invoke-interface {v3,v15} addCallback（SurfaceHolder 是接口）
      CHECK(badge->code[56] == 0x206e);  // invoke-virtual setOnClickListener
      CHECK(badge->code[93] == 0xF95b);  // iput-object v9, v15 __td_dbg_ribbon_sv（D-INT-115）
      CHECK(badge->code[123] == 0x206e);  // invoke-virtual setVisibility（面板初态 GONE；fixup 在 124）
      CHECK(badge->code[155] == 0xF65b);  // iput-object v6, v15 __td_dbg_panel_sv（D-INT-115；+9）
      CHECK(badge->code[378] == 0x206e);  // invoke-virtual postFrameCallback（fixup 在 379；+9）
      CHECK(badge->code[381] == 0x000e);  // return-void（末尾，单出口；+9）
    }
    CHECK(badge->ref_fixups.size() == 105);  // +2：rightMargin/bottomMargin
    // 密度与视口 + 密度字段。
    const DexRefFixup* f_den = find_fixup(*badge, 15);
    CHECK(f_den != nullptr && f_den->kind == DexRefFixup::Kind::Field &&
          f_den->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_den->name == "__td_dbg_density" && f_den->proto == "F");
    // S4-SF：scaledDensity 与窗口宽高存字段（字号 sp × scaledDensity，
    // 脚注取窗口像素尺寸）。
    const DexRefFixup* f_sden = find_fixup(*badge, 19);
    CHECK(f_sden != nullptr && f_sden->kind == DexRefFixup::Kind::Field &&
          f_sden->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_sden->name == "__td_dbg_scaled_density" &&
          f_sden->proto == "F");
    const DexRefFixup* f_ww = find_fixup(*badge, 21);
    CHECK(f_ww != nullptr && f_ww->kind == DexRefFixup::Kind::Field &&
          f_ww->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_ww->name == "__td_dbg_win_w" && f_ww->proto == "I");
    const DexRefFixup* f_wh = find_fixup(*badge, 23);
    CHECK(f_wh != nullptr && f_wh->kind == DexRefFixup::Kind::Field &&
          f_wh->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_wh->name == "__td_dbg_win_h" && f_wh->proto == "I");
    // D-INT-115：状态栏高读法已废（getIdentifier +
    // getDimensionPixelSize 与三串常量均已删）；setupDebugSurface
    // 里不再有字符串引用（见下负面对照）。
    // getDecorView 后 check-cast 到 ViewGroup（类型引用）。
    const DexRefFixup* f_vg = find_fixup(*badge, 33);
    CHECK(f_vg != nullptr && f_vg->kind == DexRefFixup::Kind::Type &&
          f_vg->value == "Landroid/view/ViewGroup;");
    // 缎带 SurfaceView：类型 + <init> + Z-order + 格式 + holder 回调。
    const DexRefFixup* f_sv = find_fixup(*badge, 35);
    CHECK(f_sv != nullptr && f_sv->kind == DexRefFixup::Kind::Type &&
          f_sv->value == "Landroid/view/SurfaceView;");
    const DexRefFixup* f_z = find_fixup(*badge, 41);
    CHECK(f_z != nullptr && f_z->kind == DexRefFixup::Kind::Method &&
          f_z->class_desc == "Landroid/view/SurfaceView;" &&
          f_z->name == "setZOrderOnTop" && f_z->proto == "(Z)V");
    // D-INT-113：setFormat 在 SurfaceHolder 上（SurfaceView 无此方法，
    // 旧版接收者写错致真机 NoSuchMethodError）。先 getHolder（码元 62）、
    // 再对 holder 调 setFormat（码元 67）。
    const DexRefFixup* f_holder = find_fixup(*badge, 44);
    CHECK(f_holder != nullptr &&
          f_holder->kind == DexRefFixup::Kind::Method &&
          f_holder->class_desc == "Landroid/view/SurfaceView;" &&
          f_holder->name == "getHolder" &&
          f_holder->proto == "()Landroid/view/SurfaceHolder;");
    const DexRefFixup* f_fmt = find_fixup(*badge, 49);
    CHECK(f_fmt != nullptr && f_fmt->kind == DexRefFixup::Kind::Method &&
          f_fmt->class_desc == "Landroid/view/SurfaceHolder;" &&
          f_fmt->name == "setFormat" && f_fmt->proto == "(I)V");
    const DexRefFixup* f_cb = find_fixup(*badge, 52);
    CHECK(f_cb != nullptr && f_cb->kind == DexRefFixup::Kind::Method &&
          f_cb->class_desc == "Landroid/view/SurfaceHolder;" &&
          f_cb->name == "addCallback" &&
          f_cb->proto == "(Landroid/view/SurfaceHolder$Callback;)V");
    const DexRefFixup* f_rh = find_fixup(*badge, 55);
    CHECK(f_rh != nullptr && f_rh->kind == DexRefFixup::Kind::Field &&
          f_rh->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_rh->name == "__td_dbg_ribbon_holder" &&
          f_rh->proto == "Landroid/view/SurfaceHolder;");
    const DexRefFixup* f_click = find_fixup(*badge, 57);
    CHECK(f_click != nullptr && f_click->kind == DexRefFixup::Kind::Method &&
          f_click->class_desc == "Landroid/view/View;" &&
          f_click->name == "setOnClickListener" &&
          f_click->proto == "(Landroid/view/View$OnClickListener;)V");
    // 面板 SurfaceView：同款 Z-order/格式/holder 回调 + 先 GONE 再 addView。
    const DexRefFixup* f_z2 = find_fixup(*badge, 102);
    CHECK(f_z2 != nullptr && f_z2->kind == DexRefFixup::Kind::Method &&
          f_z2->class_desc == "Landroid/view/SurfaceView;" &&
          f_z2->name == "setZOrderOnTop" && f_z2->proto == "(Z)V");
    const DexRefFixup* f_ph = find_fixup(*badge, 116);
    CHECK(f_ph != nullptr && f_ph->kind == DexRefFixup::Kind::Field &&
          f_ph->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_ph->name == "__td_dbg_panel_holder" &&
          f_ph->proto == "Landroid/view/SurfaceHolder;");
    const DexRefFixup* f_vis = find_fixup(*badge, 124);
    CHECK(f_vis != nullptr && f_vis->kind == DexRefFixup::Kind::Method &&
          f_vis->class_desc == "Landroid/view/View;" &&
          f_vis->name == "setVisibility" && f_vis->proto == "(I)V");
    // 两块 View 都经 ViewGroup.addView 加进 decor view（面板的
    // addView 在 margin 写入之后，+9）。
    for (uint32_t off : {91u, 153u}) {
      const DexRefFixup* f_add = find_fixup(*badge, off);
      CHECK(f_add != nullptr && f_add->kind == DexRefFixup::Kind::Method &&
            f_add->class_desc == "Landroid/view/ViewGroup;" &&
            f_add->name == "addView" &&
            f_add->proto == "(Landroid/view/View;"
                             "Landroid/view/ViewGroup$LayoutParams;)V");
    }
    // S4-SF：8 支 Paint（new-instance + <init> + setAntiAlias +
    // setTypeface + setTextSize + 颜色）存字段；无 native 接线
    // （nativeOnDebugSetup / nativeOnDebugIsExpanded 已删，初态恒
    // 收起）——只剩帧回调挂接。
    for (uint32_t off : {160u, 188u, 205u, 233u, 263u, 287u, 315u, 345u}) {
      const DexRefFixup* f_paint = find_fixup(*badge, off);
      CHECK(f_paint != nullptr &&
            f_paint->kind == DexRefFixup::Kind::Type &&
            f_paint->value == "Landroid/graphics/Paint;");
    }
    const DexRefFixup* f_paint_init = find_fixup(*badge, 162);
    CHECK(f_paint_init != nullptr &&
          f_paint_init->kind == DexRefFixup::Kind::Method &&
          f_paint_init->class_desc == "Landroid/graphics/Paint;" &&
          f_paint_init->name == "<init>" && f_paint_init->proto == "()V");
    const DexRefFixup* f_aa = find_fixup(*badge, 166);
    CHECK(f_aa != nullptr && f_aa->kind == DexRefFixup::Kind::Method &&
          f_aa->class_desc == "Landroid/graphics/Paint;" &&
          f_aa->name == "setAntiAlias" && f_aa->proto == "(Z)V");
    const DexRefFixup* f_tf = find_fixup(*badge, 171);
    CHECK(f_tf != nullptr && f_tf->kind == DexRefFixup::Kind::Method &&
          f_tf->class_desc == "Landroid/graphics/Paint;" &&
          f_tf->name == "setTypeface" &&
          f_tf->proto == "(Landroid/graphics/Typeface;)"
                          "Landroid/graphics/Typeface;");
    const DexRefFixup* f_ts = find_fixup(*badge, 179);
    CHECK(f_ts != nullptr && f_ts->kind == DexRefFixup::Kind::Method &&
          f_ts->class_desc == "Landroid/graphics/Paint;" &&
          f_ts->name == "setTextSize" && f_ts->proto == "(F)V");
    const DexRefFixup* f_pc = find_fixup(*badge, 183);
    CHECK(f_pc != nullptr && f_pc->kind == DexRefFixup::Kind::Method &&
          f_pc->class_desc == "Landroid/graphics/Paint;" &&
          f_pc->name == "setColor" && f_pc->proto == "(I)V");
    const DexRefFixup* f_prt = find_fixup(*badge, 186);
    CHECK(f_prt != nullptr && f_prt->kind == DexRefFixup::Kind::Field &&
          f_prt->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_prt->name == "__td_dbg_paint_ribbon_text" &&
          f_prt->proto == "Landroid/graphics/Paint;");
    const DexRefFixup* f_post = find_fixup(*badge, 379);
    CHECK(f_post != nullptr && f_post->kind == DexRefFixup::Kind::Method &&
          f_post->class_desc == "Landroid/view/Choreographer;" &&
          f_post->name == "postFrameCallback" &&
          f_post->proto == "(Landroid/view/Choreographer$FrameCallback;)V");
    // D-INT-115：两块 View 存字段（此前只声明未写，onClick 读
    // panel_sv 得 null 即 NPE；探针读 ribbon_sv）。
    const DexRefFixup* f_rsv = find_fixup(*badge, 94);
    CHECK(f_rsv != nullptr && f_rsv->kind == DexRefFixup::Kind::Field &&
          f_rsv->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_rsv->name == "__td_dbg_ribbon_sv" &&
          f_rsv->proto == "Landroid/view/SurfaceView;");
    const DexRefFixup* f_psv = find_fixup(*badge, 156);
    CHECK(f_psv != nullptr && f_psv->kind == DexRefFixup::Kind::Field &&
          f_psv->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_psv->name == "__td_dbg_panel_sv" &&
          f_psv->proto == "Landroid/view/SurfaceView;");
    // H-9（面板外观）：面板 LayoutParams 的右/下 margin 各 16dp，
    // 在 addView 之前写（fixup 149/151；dp→px 的 const 16.0f 在
    // 其前）。margin 全 0 的旧版（贴边）在此失败。
    const DexRefFixup* f_mr = find_fixup(*badge, 149);
    CHECK(f_mr != nullptr && f_mr->kind == DexRefFixup::Kind::Field &&
          f_mr->class_desc == "Landroid/view/ViewGroup$MarginLayoutParams;" &&
          f_mr->name == "rightMargin" && f_mr->proto == "I");
    const DexRefFixup* f_mb = find_fixup(*badge, 151);
    CHECK(f_mb != nullptr && f_mb->kind == DexRefFixup::Kind::Field &&
          f_mb->class_desc == "Landroid/view/ViewGroup$MarginLayoutParams;" &&
          f_mb->name == "bottomMargin" && f_mb->proto == "I");
    // 负面对照（Dialog 版残留）：D-INT-115 起 setupDebugSurface
    // 里无字符串引用（状态栏三串已随 getIdentifier 读法删掉；
    // S4-SF 起 DEBUG/标题/FPS 等文字在 DEX 侧系统字体绘制里，
    // 不在 setup 体内）、无 Dialog/TextView 引用、无旧 8 字段
    // 引用、无旧 debug native 引用。
    for (const DexRefFixup& f : badge->ref_fixups) {
      CHECK(f.kind != DexRefFixup::Kind::String);
      CHECK(f.class_desc != "Landroid/app/Dialog;");
      CHECK(f.class_desc != "Landroid/widget/TextView;");
      CHECK(f.name != "__td_dbg_panel" && f.name != "__td_dbg_ribbon" &&
            f.name != "__td_dbg_ribbon_dlg" &&
            f.name != "__td_dbg_panel_dlg" &&
            f.name != "__td_dbg_tv_fps" && f.name != "__td_dbg_tv_frame" &&
            f.name != "__td_dbg_tv_framed");
      CHECK(f.name != "nativeOnDebugSetup" &&
            f.name != "nativeOnDebugIsExpanded" &&
            f.name != "nativeOnDebugToggle" &&
            f.name != "nativeOnDebugSurfaceCreated" &&
            f.name != "nativeOnDebugSurfaceChanged" &&
            f.name != "nativeOnDebugSurfaceDestroyed" &&
            f.name != "nativeOnDebugFrame");
    }
    // D-INT-115 框内裁切算术负面对照（单位：十分 dp，整数算无浮点误差）：
    // 斜带半高垂向 42.4dp（(104*sin45°+16*cos45°)/2），文字框
    // （200×40px @密度 3.0 = 66.7×13.3dp）半高垂向 28.3dp
    // （(66.7+13.3)*sin45°/2）。旧中心局部 (34,8)dp：文字框顶 =
    // 8-28.3 = -20.3dp < 0（框内被裁，“DE”缺失）；新中心局部
    // (43,43)dp：带顶 = 43-42.4 = 0.6dp ≥ 0、带底 = 85.4dp ≤ 86dp、
    // 文字框顶 = 43-28.3 = 14.7dp ≥ 0、文字框底 = 71.3dp ≤ 86dp，
    // 带子与文字全在 surface 内；屏上文字框顶 = 30-28.3 = 1.7dp ≥ 0
    // （全文在屏内），带顶 = 30-42.4 = -12.4dp < 0（由屏幕角裁，
    // 与 HuxerUI 一致）。
    {
      int old_text_top_t = 80 - 283;       // -203（十分 dp，< 0 被裁）
      int band_top_t = 430 - 424;          // 6（十分 dp，≥ 0）
      int band_bottom_t = 430 + 424;       // 854（十分 dp，≤ 860）
      int text_top_t = 430 - 283;          // 147（十分 dp，≥ 0）
      int text_bottom_t = 430 + 283;       // 713（十分 dp，≤ 860）
      int screen_text_top_t = 300 - 283;   // 17（十分 dp，≥ 0）
      int screen_band_top_t = 300 - 424;   // -124（十分 dp，< 0 角裁）
      CHECK(old_text_top_t < 0);
      CHECK(band_top_t >= 0 && band_bottom_t <= 860);
      CHECK(text_top_t >= 0 && text_bottom_t <= 860);
      CHECK(screen_text_top_t >= 0);
      CHECK(screen_band_top_t < 0);
    }
  }
  // S4-DBG：载体实现三 debug 接口（点按/帧回调/surface 回调），
  // 加 25 个 debug 实例字段（4 个 SurfaceView/holder + 9 个采样
  // + scaled_density/win_w/win_h/expanded/8 Paint，S4-SF）；
  // insets 接口已删（缎带不再按 insets 下移）。八 debug 方法
  // （setup/onClick/doFrame/3 surface 回调 + 2 绘制方法）存在且
  // 形态正确。
  // D-75 H4：再加 Runnable 接口（唤醒 tick）与 __td_ui_handler
  // 字段——接口 4 个、字段 27 个（mNativeHandle + 25 debug +
  // 1 Handler）。
  CHECK(cls.interfaces.size() == 4);
  CHECK(std::find(cls.interfaces.begin(), cls.interfaces.end(),
                  "android/view/View$OnClickListener") !=
        cls.interfaces.end());
  CHECK(std::find(cls.interfaces.begin(), cls.interfaces.end(),
                  "android/view/Choreographer$FrameCallback") !=
        cls.interfaces.end());
  CHECK(std::find(cls.interfaces.begin(), cls.interfaces.end(),
                  "android/view/SurfaceHolder$Callback") !=
        cls.interfaces.end());
  CHECK(std::find(cls.interfaces.begin(), cls.interfaces.end(),
                  "java/lang/Runnable") != cls.interfaces.end());
  CHECK(std::find(cls.interfaces.begin(), cls.interfaces.end(),
                  "android/view/View$OnApplyWindowInsetsListener") ==
        cls.interfaces.end());
  CHECK(cls.fields.size() == 27);  // mNativeHandle + 25 debug 字段 + 1 Handler
  auto has_dbg_field = [&](const char* name, const char* type) {
    for (const CarrierField& f : cls.fields)
      if (f.name == name && f.type == type && f.access_flags == 0x2)
        return true;
    return false;
  };
  CHECK(has_dbg_field("__td_dbg_ribbon_sv", "Landroid/view/SurfaceView;"));
  CHECK(has_dbg_field("__td_dbg_panel_sv", "Landroid/view/SurfaceView;"));
  CHECK(has_dbg_field("__td_dbg_ribbon_holder", "Landroid/view/SurfaceHolder;"));
  CHECK(has_dbg_field("__td_dbg_panel_holder", "Landroid/view/SurfaceHolder;"));
  CHECK(has_dbg_field("__td_dbg_density", "F"));
  CHECK(has_dbg_field("__td_dbg_scaled_density", "F"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_win_w", "I"));           // S4-SF
  CHECK(has_dbg_field("__td_dbg_win_h", "I"));           // S4-SF
  CHECK(has_dbg_field("__td_dbg_expanded", "Z"));        // S4-SF：回 DEX 字段
  CHECK(has_dbg_field("__td_dbg_paint_ribbon_text",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_ribbon_rect",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_title",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_live",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_card_label",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_card_value",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_card_detail",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_paint_footer",
                      "Landroid/graphics/Paint;"));  // S4-SF
  CHECK(has_dbg_field("__td_dbg_win_start", "J"));
  CHECK(has_dbg_field("__td_dbg_win_frames", "I"));
  CHECK(has_dbg_field("__td_dbg_total_frames", "I"));
  CHECK(has_dbg_field("__td_dbg_frame_last", "I"));
  CHECK(has_dbg_field("__td_dbg_frame_max", "I"));
  CHECK(has_dbg_field("__td_dbg_frame_max_last", "I"));
  CHECK(has_dbg_field("__td_dbg_fps", "I"));
  CHECK(has_dbg_field("__td_dbg_prev_ms", "J"));
  // 删掉的 7 个字段须一个都不在（S4-SF：__td_dbg_expanded 已恢复，
  // 不在死名单里）。
  for (const char* dead : {"__td_dbg_panel", "__td_dbg_ribbon",
                           "__td_dbg_ribbon_dlg", "__td_dbg_panel_dlg",
                           "__td_dbg_tv_fps", "__td_dbg_tv_frame",
                           "__td_dbg_tv_framed"}) {
    bool found = false;
    for (const CarrierField& f : cls.fields)
      if (f.name == dead) found = true;
    CHECK(!found);
  }
  // D-75 H4：唤醒接线字段与 native 方法（Handler 字段 private，
  // native 方法 0x109，与其余载体 native 同款）。
  CHECK(has_dbg_field("__td_ui_handler", "Landroid/os/Handler;"));
  const CarrierMethod* nat_ui = find_method(cls, "nativeOnUiResume");
  CHECK(nat_ui != nullptr);
  if (nat_ui != nullptr) {
    CHECK(nat_ui->descriptor == "()V");
    CHECK(nat_ui->access_flags == 0x109);  // PUBLIC|STATIC|NATIVE
    CHECK(nat_ui->code.empty());
  }
  // D-75 H4：run()V——public，体为 invoke-static nativeOnUiResume
  // 后 return（4 码元，单出口）。
  const CarrierMethod* run = find_method(cls, "run");
  CHECK(run != nullptr);
  if (run != nullptr) {
    CHECK(run->descriptor == "()V");
    CHECK(run->access_flags == 0x1);  // PUBLIC（接口实现）
    CHECK(run->registers_size == 1);
    CHECK(run->ins_size == 1);
    CHECK(run->outs_size == 0);  // invoke-static 0 参
    CHECK(run->code.size() == 4);
    if (run->code.size() == 4) {
      CHECK(run->code[0] == 0x0071);  // invoke-static { } 0 参
      CHECK(run->code[3] == 0x000e);  // return-void（末尾，单出口）
    }
    const DexRefFixup* f_run = find_fixup(*run, 1);
    CHECK(f_run != nullptr && f_run->kind == DexRefFixup::Kind::Method &&
          f_run->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_run->name == "nativeOnUiResume" && f_run->proto == "()V");
  }
  // S4-SF：onClick 换体——读 DEX 字段 __td_dbg_expanded、xor 1
  // 翻转写回、拼 "dbg onclick toggle expanded=%d" 走
  // nativeOnDebugLog、据新值置面板显隐（展开路 VISIBLE=0、收起路
  // GONE=8）。不再调 nativeOnDebugToggle、不再读写 Dialog。
  const CarrierMethod* click = find_method(cls, "onClick");
  CHECK(click != nullptr);
  if (click != nullptr) {
    CHECK(click->descriptor == "(Landroid/view/View;)V");
    CHECK(click->access_flags == 0x1);  // PUBLIC（接口实现）
    CHECK(click->registers_size == 9);
    CHECK(click->ins_size == 2);
    CHECK(click->outs_size == 2);
    CHECK(click->code.size() == 44);
    if (click->code.size() == 44) {
      CHECK(click->code[0] == 0x7055);   // iget-boolean v0, v7, __td_dbg_expanded
      CHECK(click->code[2] == 0x1112);   // const/4 v1, 1
      CHECK(click->code[3] == 0x0097);   // xor-int v0, v0, v1（翻转）
      CHECK(click->code[5] == 0x705c);   // iput-boolean v0, v7, __td_dbg_expanded
      CHECK(click->code[7] == 0x011a);   // const-string v1（诊断格式串）
      CHECK(click->code[26] == 0x0038);  // if-eqz v0（收起 → GONE 路）
      CHECK(click->code[28] == 0x7654);  // iget-object v6, v7, __td_dbg_panel_sv（展开路）
      CHECK(click->code[30] == 0x0112);  // const/4 v1, 0（VISIBLE）
      CHECK(click->code[31] == 0x206e);  // invoke-virtual setVisibility
      CHECK(click->code[34] == 0x0029);  // goto/16（跳过 GONE 路）
      CHECK(click->code[36] == 0x7654);  // iget-object v6, v7, __td_dbg_panel_sv（收起路）
      CHECK(click->code[38] == 0x0113);  // const/4 v1, 8（GONE）
      CHECK(click->code[40] == 0x206e);  // invoke-virtual setVisibility
      CHECK(click->code[43] == 0x000e);  // return-void（末尾，单出口）
    }
    const DexRefFixup* f_exp_get = find_fixup(*click, 1);
    CHECK(f_exp_get != nullptr &&
          f_exp_get->kind == DexRefFixup::Kind::Field &&
          f_exp_get->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_exp_get->name == "__td_dbg_expanded" && f_exp_get->proto == "Z");
    const DexRefFixup* f_exp_put = find_fixup(*click, 6);
    CHECK(f_exp_put != nullptr &&
          f_exp_put->kind == DexRefFixup::Kind::Field &&
          f_exp_put->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_exp_put->name == "__td_dbg_expanded" &&
          f_exp_put->proto == "Z");
    const DexRefFixup* f_str = find_fixup(*click, 8);
    CHECK(f_str != nullptr && f_str->kind == DexRefFixup::Kind::String &&
          f_str->value == "dbg onclick toggle expanded=%d");
    const DexRefFixup* f_fmt = find_fixup(*click, 20);
    CHECK(f_fmt != nullptr && f_fmt->kind == DexRefFixup::Kind::Method &&
          f_fmt->class_desc == "Ljava/lang/String;" &&
          f_fmt->name == "format" &&
          f_fmt->proto == "(Ljava/lang/String;[Ljava/lang/Object;)"
                           "Ljava/lang/String;");
    const DexRefFixup* f_log = find_fixup(*click, 24);
    CHECK(f_log != nullptr && f_log->kind == DexRefFixup::Kind::Method &&
          f_log->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_log->name == "nativeOnDebugLog" &&
          f_log->proto == "(Ljava/lang/String;)V");
    for (uint32_t off : {29u, 37u}) {
      const DexRefFixup* f_sv = find_fixup(*click, off);
      CHECK(f_sv != nullptr && f_sv->kind == DexRefFixup::Kind::Field &&
            f_sv->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
            f_sv->name == "__td_dbg_panel_sv" &&
            f_sv->proto == "Landroid/view/SurfaceView;");
    }
    for (uint32_t off : {32u, 41u}) {
      const DexRefFixup* f_vis = find_fixup(*click, off);
      CHECK(f_vis != nullptr && f_vis->kind == DexRefFixup::Kind::Method &&
            f_vis->class_desc == "Landroid/view/View;" &&
            f_vis->name == "setVisibility" && f_vis->proto == "(I)V");
    }
    // 负面对照：无 Dialog show/dismiss、无面板 Dialog 字段、
    // 无旧 nativeOnDebugToggle。
    for (const DexRefFixup& f : click->ref_fixups) {
      CHECK(f.class_desc != "Landroid/app/Dialog;");
      CHECK(f.name != "show" && f.name != "dismiss");
      CHECK(f.name != "__td_dbg_panel_dlg");
      CHECK(f.name != "nativeOnDebugToggle");
    }
  }
  // S4-DBG：dismissDebugDialogs 已删（SurfaceView 无 WindowLeaked，
  // 释放由 surfaceDestroyed + td_on_destroy 兜底）；addDebugBadge
  // 已改名 setupDebugSurface。两旧方法须一个都不在。
  CHECK(find_method(cls, "dismissDebugDialogs") == nullptr);
  CHECK(find_method(cls, "addDebugBadge") == nullptr);
  // S4-SF：三个 surface 回调（载体直实现 SurfaceHolder$Callback；
  // holder 以引用相等区分 kind 0 缎带 / 1 面板，未知 holder 直接
  // return；三者均为单出口共享 return）。拼诊断行走
  // nativeOnDebugLog（格式串逐字），再 DEX 侧直接画：缎带画
  // drawDebugRibbon；面板只在展开（__td_dbg_expanded）时画
  // drawDebugPanel(fps, frame_max_last)；destroyed 只拼行、不画。
  const CarrierMethod* created = find_method(cls, "surfaceCreated");
  CHECK(created != nullptr);
  if (created != nullptr) {
    CHECK(created->descriptor == "(Landroid/view/SurfaceHolder;)V");
    CHECK(created->access_flags == 0x1);  // PUBLIC（接口实现）
    CHECK(created->registers_size == 8);
    CHECK(created->ins_size == 2);
    CHECK(created->outs_size == 4);
    CHECK(created->code.size() == 52);
    if (created->code.size() == 52) {
      CHECK(created->code[0] == 0x6154);   // iget-object v1, v6, __td_dbg_ribbon_holder
      CHECK(created->code[2] == 0x7132);   // if-eq v1, v7（holder == ribbon_holder → kind 0）
      CHECK(created->code[4] == 0x6154);   // iget-object v1, v6, __td_dbg_panel_holder
      CHECK(created->code[6] == 0x7132);   // if-eq v1, v7（holder == panel_holder → kind 1）
      CHECK(created->code[8] == 0x0029);   // goto/16（未知 holder → return）
      CHECK(created->code[10] == 0x0012);  // const/4 v2, 0（kind 0）
      CHECK(created->code[13] == 0x1012);  // const/4 v1, 1（kind 1）
      CHECK(created->code[14] == 0x011a);  // const-string v1（诊断格式串）
      CHECK(created->code[33] == 0x0038);  // if-eqz v0（kind 0 → 只画缎带）
      CHECK(created->code[35] == 0x6155);  // iget-boolean v5, v6, __td_dbg_expanded（面板门）
      CHECK(created->code[37] == 0x0138);  // if-eqz v5（未展开 → return）
      CHECK(created->code[43] == 0x3070);  // invoke-direct drawDebugPanel
      CHECK(created->code[48] == 0x1070);  // invoke-direct drawDebugRibbon
      CHECK(created->code[51] == 0x000e);  // return-void（末尾，单出口）
    }
    const DexRefFixup* f_rh = find_fixup(*created, 1);
    CHECK(f_rh != nullptr && f_rh->kind == DexRefFixup::Kind::Field &&
          f_rh->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_rh->name == "__td_dbg_ribbon_holder" &&
          f_rh->proto == "Landroid/view/SurfaceHolder;");
    const DexRefFixup* f_ph = find_fixup(*created, 5);
    CHECK(f_ph != nullptr && f_ph->kind == DexRefFixup::Kind::Field &&
          f_ph->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_ph->name == "__td_dbg_panel_holder" &&
          f_ph->proto == "Landroid/view/SurfaceHolder;");
    const DexRefFixup* f_str = find_fixup(*created, 15);
    CHECK(f_str != nullptr && f_str->kind == DexRefFixup::Kind::String &&
          f_str->value == "dbg surface created kind=%d");
    const DexRefFixup* f_log = find_fixup(*created, 31);
    CHECK(f_log != nullptr && f_log->kind == DexRefFixup::Kind::Method &&
          f_log->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_log->name == "nativeOnDebugLog" &&
          f_log->proto == "(Ljava/lang/String;)V");
    const DexRefFixup* f_exp = find_fixup(*created, 36);
    CHECK(f_exp != nullptr && f_exp->kind == DexRefFixup::Kind::Field &&
          f_exp->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_exp->name == "__td_dbg_expanded" && f_exp->proto == "Z");
    const DexRefFixup* f_panel = find_fixup(*created, 44);
    CHECK(f_panel != nullptr && f_panel->kind == DexRefFixup::Kind::Method &&
          f_panel->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_panel->name == "drawDebugPanel" && f_panel->proto == "(II)V");
    const DexRefFixup* f_ribbon = find_fixup(*created, 49);
    CHECK(f_ribbon != nullptr &&
          f_ribbon->kind == DexRefFixup::Kind::Method &&
          f_ribbon->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_ribbon->name == "drawDebugRibbon" && f_ribbon->proto == "()V");
    // 负面对照：无 getSurface、无旧 nativeOnDebugSurfaceCreated。
    for (const DexRefFixup& f : created->ref_fixups) {
      CHECK(f.name != "getSurface");
      CHECK(f.name != "nativeOnDebugSurfaceCreated");
    }
  }
  const CarrierMethod* changed = find_method(cls, "surfaceChanged");
  CHECK(changed != nullptr);
  if (changed != nullptr) {
    CHECK(changed->descriptor == "(Landroid/view/SurfaceHolder;III)V");
    CHECK(changed->access_flags == 0x1);
    CHECK(changed->registers_size == 12);
    CHECK(changed->ins_size == 5);
    CHECK(changed->outs_size == 5);
    CHECK(changed->code.size() == 66);
    if (changed->code.size() == 66) {
      CHECK(changed->code[0] == 0x7154);   // iget-object v1, v7, __td_dbg_ribbon_holder
      CHECK(changed->code[2] == 0x8132);   // if-eq v1, v8（kind 0）
      CHECK(changed->code[4] == 0x7154);   // iget-object v1, v7, __td_dbg_panel_holder
      CHECK(changed->code[6] == 0x8132);   // if-eq v1, v8（kind 1）
      CHECK(changed->code[8] == 0x0029);   // goto/16（未知 holder → return）
      CHECK(changed->code[10] == 0x0012);  // const/4 v2, 0（kind 0）
      CHECK(changed->code[13] == 0x1012);  // const/4 v1, 1（kind 1）
      CHECK(changed->code[14] == 0x011a);  // const-string v1（诊断格式串）
      CHECK(changed->code[47] == 0x0038);  // if-eqz v0（kind 0 → 只画缎带）
      CHECK(changed->code[49] == 0x7155);  // iget-boolean v5, v7, __td_dbg_expanded（面板门）
      CHECK(changed->code[51] == 0x0138);  // if-eqz v5（未展开 → return）
      CHECK(changed->code[57] == 0x3070);  // invoke-direct drawDebugPanel
      CHECK(changed->code[62] == 0x1070);  // invoke-direct drawDebugRibbon
      CHECK(changed->code[65] == 0x000e);  // return-void（末尾，单出口）
    }
    const DexRefFixup* f_str = find_fixup(*changed, 15);
    CHECK(f_str != nullptr && f_str->kind == DexRefFixup::Kind::String &&
          f_str->value == "dbg surface changed kind=%d %dx%d");
    const DexRefFixup* f_log = find_fixup(*changed, 45);
    CHECK(f_log != nullptr && f_log->kind == DexRefFixup::Kind::Method &&
          f_log->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_log->name == "nativeOnDebugLog" &&
          f_log->proto == "(Ljava/lang/String;)V");
    const DexRefFixup* f_panel = find_fixup(*changed, 58);
    CHECK(f_panel != nullptr && f_panel->kind == DexRefFixup::Kind::Method &&
          f_panel->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_panel->name == "drawDebugPanel" && f_panel->proto == "(II)V");
    const DexRefFixup* f_ribbon = find_fixup(*changed, 63);
    CHECK(f_ribbon != nullptr &&
          f_ribbon->kind == DexRefFixup::Kind::Method &&
          f_ribbon->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_ribbon->name == "drawDebugRibbon" && f_ribbon->proto == "()V");
    for (const DexRefFixup& f : changed->ref_fixups) {
      CHECK(f.name != "getSurface");
      CHECK(f.name != "nativeOnDebugSurfaceChanged");
    }
  }
  const CarrierMethod* destroyed = find_method(cls, "surfaceDestroyed");
  CHECK(destroyed != nullptr);
  if (destroyed != nullptr) {
    CHECK(destroyed->descriptor == "(Landroid/view/SurfaceHolder;)V");
    CHECK(destroyed->access_flags == 0x1);
    CHECK(destroyed->registers_size == 8);
    CHECK(destroyed->ins_size == 2);
    CHECK(destroyed->outs_size == 4);
    CHECK(destroyed->code.size() == 34);
    if (destroyed->code.size() == 34) {
      CHECK(destroyed->code[0] == 0x6154);   // iget-object v1, v6, __td_dbg_ribbon_holder
      CHECK(destroyed->code[2] == 0x7132);   // if-eq v1, v7（kind 0）
      CHECK(destroyed->code[4] == 0x6154);   // iget-object v1, v6, __td_dbg_panel_holder
      CHECK(destroyed->code[6] == 0x7132);   // if-eq v1, v7（kind 1）
      CHECK(destroyed->code[8] == 0x0029);   // goto/16（未知 holder → return）
      CHECK(destroyed->code[10] == 0x0012);  // const/4 v2, 0（kind 0）
      CHECK(destroyed->code[13] == 0x1012);  // const/4 v1, 1（kind 1）
      CHECK(destroyed->code[14] == 0x011a);  // const-string v1（诊断格式串）
      CHECK(destroyed->code[33] == 0x000e);  // return-void（末尾，单出口）
    }
    const DexRefFixup* f_str = find_fixup(*destroyed, 15);
    CHECK(f_str != nullptr && f_str->kind == DexRefFixup::Kind::String &&
          f_str->value == "dbg surface destroyed kind=%d");
    const DexRefFixup* f_log = find_fixup(*destroyed, 31);
    CHECK(f_log != nullptr && f_log->kind == DexRefFixup::Kind::Method &&
          f_log->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_log->name == "nativeOnDebugLog" &&
          f_log->proto == "(Ljava/lang/String;)V");
    // 负面对照：destroyed 只拼行、不画（无 draw 调用）、无旧 native。
    for (const DexRefFixup& f : destroyed->ref_fixups) {
      CHECK(f.name != "drawDebugRibbon" && f.name != "drawDebugPanel");
      CHECK(f.name != "getSurface");
      CHECK(f.name != "nativeOnDebugSurfaceDestroyed");
    }
  }
  // S4-SF：7 个旧 debug native 声明全删，只剩 nativeOnDebugLog
  // 一个日志转发（签名 "(Ljava/lang/String;)V"）；7 个旧名须一个
  // 都不在（H-4）。
  for (const char* dead : {"nativeOnDebugSetup",
                           "nativeOnDebugSurfaceCreated",
                           "nativeOnDebugSurfaceChanged",
                           "nativeOnDebugSurfaceDestroyed",
                           "nativeOnDebugFrame", "nativeOnDebugToggle",
                           "nativeOnDebugIsExpanded"}) {
    CHECK(find_method(cls, dead) == nullptr);
  }
  {
    const CarrierMethod* nat = find_method(cls, "nativeOnDebugLog");
    CHECK(nat != nullptr);
    if (nat != nullptr) {
      CHECK(nat->descriptor == "(Ljava/lang/String;)V");
      CHECK(nat->access_flags == 0x109);  // PUBLIC|STATIC|NATIVE
      CHECK(nat->code.empty());
    }
  }
  // D-INT-99：onApplyWindowInsets 已删（缎带不再按 insets 下移），
  // 载体上须无此方法。
  CHECK(find_method(cls, "onApplyWindowInsets") == nullptr);
  // S4-SF：doFrame 换推送口——采样数学保留（1 秒窗口算 FPS 与
  // 帧间隔最大值）；窗口结束且展开（__td_dbg_expanded）时 DEX 侧
  // 直接画 drawDebugPanel(fps, frame_max_last)，并拼
  // "dbg fps=%d frame_max=%d ms" 走 nativeOnDebugLog；收起时不画、
  // 不拼行。两处 TextView.setText 与每帧刷新 FRAME 值文本的
  // L_update 块整个删除（旧版）。
  const CarrierMethod* frame = find_method(cls, "doFrame");
  CHECK(frame != nullptr);
  if (frame != nullptr) {
    CHECK(frame->descriptor == "(J)V");
    CHECK(frame->access_flags == 0x1);
    CHECK(frame->registers_size == 10);
    CHECK(frame->ins_size == 3);
    CHECK(frame->outs_size == 4);
    CHECK(frame->code.size() == 115);
    if (frame->code.size() == 115) {
      CHECK(frame->code[0] == 0x0071);   // invoke-static { } uptimeMillis
      CHECK(frame->code[43] == 0x0416);  // const-wide/16 v4, 1000（窗口长度）
      CHECK(frame->code[70] == 0x0638);  // if-eqz v6（未展开 → 跳过画面板与拼行）
      CHECK(frame->code[72] == 0x3070);  // invoke-direct drawDebugPanel
      CHECK(frame->code[114] == 0x000e);  // return-void（末尾，单出口）
    }
    const DexRefFixup* f_clk = find_fixup(*frame, 1);
    CHECK(f_clk != nullptr && f_clk->kind == DexRefFixup::Kind::Method &&
          f_clk->class_desc == "Landroid/os/SystemClock;" &&
          f_clk->name == "uptimeMillis" && f_clk->proto == "()J");
    const DexRefFixup* f_draw = find_fixup(*frame, 73);
    CHECK(f_draw != nullptr && f_draw->kind == DexRefFixup::Kind::Method &&
          f_draw->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_draw->name == "drawDebugPanel" && f_draw->proto == "(II)V");
    const DexRefFixup* f_str = find_fixup(*frame, 76);
    CHECK(f_str != nullptr && f_str->kind == DexRefFixup::Kind::String &&
          f_str->value == "dbg fps=%d frame_max=%d ms");
    const DexRefFixup* f_log = find_fixup(*frame, 99);
    CHECK(f_log != nullptr && f_log->kind == DexRefFixup::Kind::Method &&
          f_log->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_log->name == "nativeOnDebugLog" &&
          f_log->proto == "(Ljava/lang/String;)V");
    // 推送的两个值确是 fps 与 frame_max_last（非 win_frames/frame_max）。
    const DexRefFixup* f_fps = find_fixup(*frame, 65);
    CHECK(f_fps != nullptr && f_fps->name == "__td_dbg_fps");
    const DexRefFixup* f_fml = find_fixup(*frame, 67);
    CHECK(f_fml != nullptr && f_fml->name == "__td_dbg_frame_max_last");
    // 展开门：__td_dbg_expanded 在 drawDebugPanel 之前读。
    const DexRefFixup* f_exp = find_fixup(*frame, 69);
    CHECK(f_exp != nullptr && f_exp->name == "__td_dbg_expanded");
    // 负面对照：无 TextView.setText、无旧 nativeOnDebugFrame。
    for (const DexRefFixup& f : frame->ref_fixups) {
      CHECK(f.name != "setText");
      CHECK(f.class_desc != "Landroid/widget/TextView;");
      CHECK(f.name != "nativeOnDebugFrame");
    }
  }
  // S4-SF：H-1/H-2/H-3/H-5（设计稿 §8.2）——DEX 侧系统字体绘制
  // 的结构断言与绘制调用断言。字形正确性只由真机截图判定，
  // 主机不做像素 golden（主机无 Roboto）。
  // H-1：drawDebugRibbon 与 drawDebugPanel 两个 private 方法存在；
  // setup 建 8 支 Paint 存字段（已在 setup 块断言）。
  const CarrierMethod* ribbon = find_method(cls, "drawDebugRibbon");
  CHECK(ribbon != nullptr);
  if (ribbon != nullptr) {
    CHECK(ribbon->descriptor == "()V");
    CHECK(ribbon->access_flags == 0x2);  // PRIVATE
    CHECK(ribbon->registers_size == 16);
    CHECK(ribbon->ins_size == 1);
    CHECK(ribbon->outs_size == 6);
    CHECK(ribbon->code.size() == 118);
    // H-2：save → rotate（常量 45.0f）→ drawRect → drawText
    // （"DEBUG"）→ restore 的调用序列；rotate 前有 measureText。
    if (ribbon->code.size() == 118) {
      CHECK(ribbon->code[0] == 0xf054);   // iget-object v0, v15, __td_dbg_ribbon_holder
      CHECK(ribbon->code[55] == 0x4234);  // const/high16 45.0f（0x42340000）
      CHECK(ribbon->code[117] == 0x000e);  // return-void（末尾，单出口）
    }
    auto fixup_pos = [&](const char* name) -> int {
      for (size_t i = 0; i < ribbon->ref_fixups.size(); ++i)
        if (ribbon->ref_fixups[i].name == name) return (int)i;
      return -1;
    };
    auto fixup_off = [&](const char* name, size_t nth) -> int {
      size_t n = 0;
      for (const DexRefFixup& f : ribbon->ref_fixups) {
        if (f.name == name) {
          if (n == nth) return (int)f.code_offset;
          ++n;
        }
      }
      return -1;
    };
    int p_lock = fixup_off("lockCanvas", 0);
    int p_save = fixup_off("save", 0);
    int p_rot = fixup_off("rotate", 0);
    int p_rect = fixup_off("drawRect", 0);
    int p_text = fixup_off("drawText", 0);
    int p_restore = fixup_off("restore", 0);
    int p_unlock = fixup_off("unlockCanvasAndPost", 0);
    CHECK(p_lock >= 0 && p_save > p_lock && p_rot > p_save &&
          p_rect > p_rot && p_text > p_rect && p_restore > p_text &&
          p_unlock > p_restore);
    // 两次 measureText 均在 rotate 之前（14sp 量宽、12sp 重量）。
    int p_m1 = fixup_off("measureText", 0);
    int p_m2 = fixup_off("measureText", 1);
    CHECK(p_m1 >= 0 && p_m2 > p_m1 && p_rot > p_m2);
    // "DEBUG" 串出现两次（量宽 + 绘制）。
    int n_dbg = 0;
    for (const DexRefFixup& f : ribbon->ref_fixups)
      if (f.kind == DexRefFixup::Kind::String && f.value == "DEBUG") ++n_dbg;
    CHECK(n_dbg == 2);
    // 缎带红 0xFF9B2634（155,38,52）由 setup 的 Paint 颜色断言；
    // 此处只断言绘制用 ribbon_rect 画笔与 getFontMetrics 居中。
    CHECK(fixup_pos("getFontMetrics") >= 0);
    CHECK(fixup_pos("ascent") >= 0 && fixup_pos("descent") >= 0);
    (void)fixup_pos;
  }
  const CarrierMethod* panel = find_method(cls, "drawDebugPanel");
  CHECK(panel != nullptr);
  if (panel != nullptr) {
    CHECK(panel->descriptor == "(II)V");
    CHECK(panel->access_flags == 0x2);  // PRIVATE
    CHECK(panel->registers_size == 32);
    CHECK(panel->ins_size == 3);
    CHECK(panel->outs_size == 8);  // drawRoundRect 为 8 参 range 调用
    CHECK(panel->code.size() == 800);  // 四卡亦圆角：每卡旧卡底 13
    // 码元（设值 10 + drawRect 3）→ 新 25 码元（设值 10 + 溢出
    // v25/v26 4 + 画笔进 v8 1 + rx/ry 3 + drawRoundRect 3 + 恢复
    // 4），每卡 +12，四卡 +48（752+48）。
    auto fixup_off = [&](const char* name, size_t nth) -> int {
      size_t n = 0;
      for (const DexRefFixup& f : panel->ref_fixups) {
        if (f.name == name) {
          if (n == nth) return (int)f.code_offset;
          ++n;
        }
      }
      return -1;
    };
    // H-3：LIVE 的 drawText 之前调 measureText；含比较 + 分支
    // （fit 规则）；含 TextUtils.ellipsize 截断调用。
    int p_live_m = fixup_off("measureText", 0);
    int p_title_m = fixup_off("measureText", 1);
    int p_ellip = fixup_off("ellipsize", 0);
    // LIVE 的 drawText 是第 2 个 drawText（标题第 1 个）。
    int p_text1 = fixup_off("drawText", 0);
    int p_text2 = fixup_off("drawText", 1);
    CHECK(p_live_m >= 0 && p_title_m > p_live_m);
    CHECK(p_text1 >= 0 && p_text2 > p_text1);
    CHECK(p_live_m < p_text2);  // LIVE 量宽在 LIVE 绘制之前
    CHECK(p_ellip >= 0);
    // fit 规则的分支指令存在（if-*，0x32–0x3d 区间）。
    bool has_branch = false;
    for (uint16_t u : panel->code) {
      uint16_t op = u & 0xff;
      if (op >= 0x32 && op <= 0x3d) { has_branch = true; break; }
    }
    CHECK(has_branch);
    // 四卡 + 脚注的绘制调用：1 次 drawRect（绿点）+ 5 次
    // drawRoundRect（面板底 1 + 四卡 4，半径皆 12dp）+ 15 次
    // drawText（标题 1 + LIVE 1 + 四卡 × 3 标签/值/说明 + 脚注 1）
    // + 1 次 drawColor（清透明）。
    size_t n_rect = 0, n_text = 0, n_color = 0;
    for (const DexRefFixup& f : panel->ref_fixups) {
      if (f.name == "drawRect") ++n_rect;
      if (f.name == "drawText") ++n_text;
      if (f.name == "drawColor") ++n_color;
    }
    CHECK(n_rect == 1);  // 绿点 1（四卡已改 drawRoundRect）
    CHECK(n_text == 15);  // 标题 1 + LIVE 1 + 四卡 × 3 + 脚注 1
    CHECK(n_color == 1);  // 清透明 1 次（面板底已改 drawRoundRect）
    // H-9（面板外观·圆角卡片）：面板底与四卡皆为 drawRoundRect
    // （共 5 次，7 参 + this = 8 寄存器 range 调用，半径 12dp）而
    // 非 drawRect；先 drawColor(0, PorterDuff.Mode.CLEAR) 清透明、
    // 再画圆角（清在前）。旧直角版（1 参 drawColor、无
    // drawRoundRect、无 CLEAR）在此失败。
    size_t n_round = 0;
    bool has_clear_field = false;
    const DexRefFixup* f_round = nullptr;
    const DexRefFixup* f_clear = nullptr;
    for (const DexRefFixup& f : panel->ref_fixups) {
      if (f.name == "drawRoundRect") {
        ++n_round;
        f_round = &f;
        CHECK(f.proto == "(FFFFFFLandroid/graphics/Paint;)V");
      }
      if (f.name == "drawColor") {
        // 唯一的 drawColor 是 2 参清透明；1 参旧版已删。
        CHECK(f.proto == "(ILandroid/graphics/PorterDuff$Mode;)V");
        f_clear = &f;
      }
      if (f.name == "CLEAR" &&
          f.class_desc == "Landroid/graphics/PorterDuff$Mode;")
        has_clear_field = true;
    }
    CHECK(n_round == 5);  // 面板底 1 + 四卡 4
    CHECK(has_clear_field);
    CHECK(f_round != nullptr && f_clear != nullptr);
    if (f_round != nullptr && f_clear != nullptr)
      CHECK(f_clear->code_offset < f_round->code_offset);
    // 卡标签串逐字在 DEX 里。
    for (const char* s : {"FPS", "FRAME", "BLIT", "CMDS", "LIVE",
                          "TieDirect Performance", "Idle", "Frames/s",
                          "No painted frames", "Blit ops", "Draw calls"}) {
      bool found = false;
      for (const DexRefFixup& f : panel->ref_fixups)
        if (f.kind == DexRefFixup::Kind::String && f.value == s)
          found = true;
      CHECK(found);
    }
    // 脚注格式串逐字（"Blit --%% / %d x %d"，%% 转义后为 --%）。
    bool has_footer = false;
    for (const DexRefFixup& f : panel->ref_fixups)
      if (f.kind == DexRefFixup::Kind::String &&
          f.value == "Blit --%% / %d x %d")
        has_footer = true;
    CHECK(has_footer);
    // 窗口宽高字段在脚注 format 之前读。
    CHECK(fixup_off("__td_dbg_win_w", 0) >= 0);
    CHECK(fixup_off("__td_dbg_win_h", 0) >= 0);
    // 负面对照：面板不旋转（无 save/rotate/restore）。
    for (const DexRefFixup& f : panel->ref_fixups) {
      CHECK(f.name != "save" && f.name != "rotate" &&
            f.name != "restore");
    }
    if (panel->code.size() == 800) {
      CHECK(panel->code[799] == 0x000e);  // return-void（末尾，单出口）
    }
  }
  // H-5：5 行诊断格式串逐字在 DEX 里（onClick/surface 三回调/
  // doFrame 各一处，已逐项断言；此处汇总扫描 String.format 存在）。
  {
    const char* want[5] = {"dbg onclick toggle expanded=%d",
                           "dbg surface created kind=%d",
                           "dbg surface changed kind=%d %dx%d",
                           "dbg surface destroyed kind=%d",
                           "dbg fps=%d frame_max=%d ms"};
    for (const char* s : want) {
      bool found = false;
      for (const CarrierMethod* m :
           {click, created, changed, destroyed, frame}) {
        if (m == nullptr) continue;
        for (const DexRefFixup& f : m->ref_fixups)
          if (f.kind == DexRefFixup::Kind::String && f.value == s)
            found = true;
      }
      CHECK(found);
    }
    for (const CarrierMethod* m :
         {click, created, changed, destroyed, frame}) {
      if (m == nullptr) continue;
      bool has_fmt = false, has_log = false;
      for (const DexRefFixup& f : m->ref_fixups) {
        if (f.name == "format" &&
            f.class_desc == "Ljava/lang/String;")
          has_fmt = true;
        if (f.name == "nativeOnDebugLog") has_log = true;
      }
      CHECK(has_fmt && has_log);
    }
  }
  // onStart 包装（无用户体 → 调 super 后调 nativeOnStart）。
  const CarrierMethod* on_start = find_method(cls, "onStart");
  CHECK(on_start != nullptr);
  if (on_start != nullptr) {
    CHECK(on_start->descriptor == "()V");
    CHECK(on_start->registers_size == 3);
    CHECK(on_start->ins_size == 1);
    CHECK(on_start->outs_size == 2);
    CHECK(on_start->code.size() == 9);
    if (on_start->code.size() == 9) {
      CHECK(on_start->code[0] == 0x106f);  // invoke-super {v2}
      CHECK(on_start->code[3] == 0x2053);  // iget-wide v0, v2
      CHECK(on_start->code[5] == 0x2071);  // invoke-static {v0,v1}
      CHECK(on_start->code[8] == 0x000e);  // return-void
    }
    const DexRefFixup* f_nat = find_fixup(*on_start, 6);
    CHECK(f_nat != nullptr && f_nat->name == "nativeOnStart" &&
          f_nat->proto == "(J)V");
  }
  // S4-DBG：onDestroy 包装（无用户体 → 调 super、调
  // nativeOnDestroy；SurfaceView 无 WindowLeaked，不再调
  // dismissDebugDialogs）。
  const CarrierMethod* on_destroy = find_method(cls, "onDestroy");
  CHECK(on_destroy != nullptr);
  if (on_destroy != nullptr) {
    CHECK(on_destroy->descriptor == "()V");
    CHECK(on_destroy->registers_size == 1);
    CHECK(on_destroy->ins_size == 1);
    CHECK(on_destroy->outs_size == 1);
    CHECK(on_destroy->code.size() == 7);
    if (on_destroy->code.size() == 7) {
      CHECK(on_destroy->code[0] == 0x106f);  // invoke-super {v0}
      CHECK(on_destroy->code[3] == 0x1071);  // invoke-static {v0}
      CHECK(on_destroy->code[6] == 0x000e);  // return-void
    }
    const DexRefFixup* f_sup = find_fixup(*on_destroy, 1);
    CHECK(f_sup != nullptr && f_sup->kind == DexRefFixup::Kind::Method &&
          f_sup->class_desc == "Landroid/app/Activity;" &&
          f_sup->name == "onDestroy" && f_sup->proto == "()V");
    const DexRefFixup* f_nat = find_fixup(*on_destroy, 4);
    CHECK(f_nat != nullptr && f_nat->name == "nativeOnDestroy" &&
          f_nat->proto == "(Landroid/app/Activity;)V");
  }
  // dispatchTouchEvent / dispatchKeyEvent（同形）：iget-wide →
  // native → if-eqz v2（native 返回 0——无 .t 处理块——跳 return；
  // 非零——有处理块——落下调 super）→ return。
  // D-INT-115：此前此处是 if-nez（0x39）——if-nez 在 v2 != 0 时
  // 分支，与契约（0 跳 return、非零调 super）正好相反，shipped
  // 代码实际是“非零跳 return、0 调 super”；D-INT-114 (c) 对代码
  // 的读法是对的，补轮称“if-nez 的分支条件是 v2 == 0”才是错的
  // （if-nez 在 v2 != 0 时分支，if-eqz 才在 v2 == 0 时分支；
  // dexdump 自解 0x39 为 if-nez、目标 000c return）。修法：改用
  // if-eqz（0x38），代码与设计稿 §4.3 / S4-CF-N5 / R7 的契约一致，
  // 契约本身不动。字节断言：code[6] = 0x0238 if-eqz、code[7] = 6 →
  // code[12] return（按键）/ 探针（触摸）。
  // D-INT-115 触摸探针：dispatchTouchEvent 在 return 前调
  // nativeOnDebugDispatchProbe(this, event, super 返回值)（[12]–
  // [14]，[15] return；两路汇合于 [12]）；按键分发不调。
  // D-INT-81：寄存器须合 DEX 的 ins 规则（this = v3、事件 = v4、
  // 结果 = 局部 v2）；旧断言写的是错的 v2/v3/v4，ART 在 [0x0] 拒载。
  const CarrierMethod* dt = find_method(cls, "dispatchTouchEvent");
  const CarrierMethod* dk = find_method(cls, "dispatchKeyEvent");
  CHECK(dt != nullptr && dk != nullptr);
  if (dt != nullptr && dk != nullptr) {
    CHECK(dt->descriptor == "(Landroid/view/MotionEvent;)Z");
    CHECK(dk->descriptor == "(Landroid/view/KeyEvent;)Z");
    CHECK(dt->registers_size == 5 && dk->registers_size == 5);
    CHECK(dt->ins_size == 2 && dk->ins_size == 2);
    CHECK(dt->outs_size == 3 && dk->outs_size == 3);
    CHECK(dt->code.size() == 16 && dk->code.size() == 13);
    for (const CarrierMethod* d : {dt, dk}) {
      CHECK(d->code[0] == 0x3053);   // iget-wide v0, v3（this）
      CHECK(d->code[2] == 0x3071);   // invoke-static，3 个参数
      CHECK(d->code[4] == 0x0410);   // invoke-static {v0,v1,v4}
      CHECK(d->code[5] == 0x020a);   // move-result v2
      CHECK(d->code[6] == 0x0238);   // if-eqz v2（D-INT-115：0x39 if-nez 已废）
      CHECK(d->code[7] == 6);        // 偏移：code[6] → code[12]
      CHECK(d->code[8] == 0x206f);   // invoke-super，2 个参数
      CHECK(d->code[10] == 0x0043);  // invoke-super {v3,v4}
      CHECK(d->code[11] == 0x020a);  // move-result v2
      const DexRefFixup* f_sup = find_fixup(*d, 9);
      CHECK(f_sup != nullptr &&
            f_sup->class_desc == "Landroid/app/Activity;" &&
            f_sup->name == d->name);
    }
    // 触摸探针尾：[12] invoke-static、[13] 方法引用（回填后为方法
    // 索引，不钉 0x0000）、[14] {v3,v4,v2}、[15] return v2（唯一出口）。
    CHECK(dt->code[12] == 0x3071);  // invoke-static，3 个参数
    CHECK(dt->code[14] == 0x0243);  // invoke-static {v3,v4,v2}
    CHECK(dt->code[15] == 0x020f);  // return v2（唯一出口）
    // 按键：[12] 即 return v2（唯一出口）。
    CHECK(dk->code[12] == 0x020f);
    const DexRefFixup* f_probe = find_fixup(*dt, 13);
    CHECK(f_probe != nullptr &&
          f_probe->kind == DexRefFixup::Kind::Method &&
          f_probe->class_desc ==
              "Lcom/example/demo/TieDirectActivity;" &&
          f_probe->name == "nativeOnDebugDispatchProbe" &&
          f_probe->proto ==
              "(Landroid/app/Activity;Landroid/view/MotionEvent;I)V");
  }
  // 原生模式对照：同一 IR 默认仍是 NativeActivity；S4-CF-N2 (a)
  // 起原生载体亦有 onCreate 包装（takeSurface），但无 Activity
  // 模式的 native 声明；S4-CF-N4 (b) 起原生载体亦有 dispatch
  // 覆写（takeInputQueue + dispatch ×2 + native ×2）。
  Diagnostics diags2;
  CarrierSet set2 = build_carriers(ir, ir.module_name, nullptr, diags2);
  CHECK(!diags2.has_errors());
  CHECK(set2.classes.size() == 1);
  CHECK(set2.classes[0].super_name == "android/app/NativeActivity");
  CHECK(set2.classes[0].methods.size() == 21);  // 同上（原生载体；D-INT-115：+ 1 dispatch 探针 native 声明；S4-SF：− 7 + 1 + 2）
  CHECK(find_method(set2.classes[0], "nativeOnActivityCreate") == nullptr);
  CHECK(find_method(set2.classes[0], "onCreate") != nullptr);
  CHECK(find_method(set2.classes[0], "dispatchTouchEvent") != nullptr);
  CHECK(find_method(set2.classes[0], "dispatchKeyEvent") != nullptr);
}

// D-INT-81：dispatch 覆写的寄存器布局须合 DEX 的 ins 规则——
// ins 必须是最高的 ins_size 个寄存器（this = registers_size -
// ins_size，事件 = registers_size - 1），结果须用局部寄存器。
// 旧版把 this 写成 v2（入口未定义的局部寄存器），ART 在 [0x0]
// 首条 iget 即拒载整个类。本测试直接断言该规则，不只断言字节，
// 今后模板改布局而违规则时仍会失败。
static void test_dispatch_method_ins_registers() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "demo");
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  for (const char* name : {"dispatchTouchEvent", "dispatchKeyEvent"}) {
    const CarrierMethod* d = find_method(*cls, name);
    CHECK(d != nullptr);
    if (d == nullptr) continue;
    const int this_reg = d->registers_size - d->ins_size;
    const int event_reg = d->registers_size - 1;
    // D-INT-115：触摸 16 码元（+ 探针 invoke/占位/regs/return），
    // 按键 13 码元不变；return 在触摸 [15]、按键 [12]。
    const size_t want_size =
        strcmp(name, "dispatchTouchEvent") == 0 ? 16u : 13u;
    const size_t ret_idx =
        strcmp(name, "dispatchTouchEvent") == 0 ? 15u : 12u;
    CHECK(d->code.size() == want_size);
    if (d->code.size() != want_size) continue;
    // iget-wide v0, this（B 字段，bits 12-15）
    CHECK(((d->code[0] >> 12) & 0xF) == this_reg);
    // invoke-static {v0, v1, event}（unit2 的 E 字段，bits 8-11）
    CHECK(((d->code[4] >> 8) & 0xF) == event_reg);
    // move-result / if-eqz / return 的目标须是局部寄存器（< this_reg）
    CHECK(((d->code[5] >> 8) & 0xF) < this_reg);
    CHECK(((d->code[6] >> 8) & 0xF) < this_reg);
    CHECK(((d->code[ret_idx] >> 8) & 0xF) < this_reg);
    // invoke-super {this, event}（unit2 的 C、D 字段）
    CHECK((d->code[10] & 0xF) == this_reg);
    CHECK(((d->code[10] >> 4) & 0xF) == event_reg);
  }
}

// D-INT-115 补：dispatch 探针只在 debug 构建时加。正式版
// （debug_build = false）的 dispatchTouchEvent 须回 13 码元、
// [12] 即 return、无探针 fixup、无 nativeOnDebugDispatchProbe
// 方法声明——否则 fixup 会在 DEX 方法表里建该引用、正式版 DEX
// 漏 1 条 debug 串（V-DBG-8 要求 0 条；dint115 首版打包实测漏
// 出：release 两包 strings 各 1 条 nativeOnDebugDispatchProbe，
// dint114b 为 0）。负面对照：debug 构建仍为 16 码元（探针在）。
static void test_dispatch_probe_debug_only_dint115() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  CarrierSet rel = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "demo",
                                  false);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(rel, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(find_method(*cls, "nativeOnDebugDispatchProbe") == nullptr);
  const CarrierMethod* dt = find_method(*cls, "dispatchTouchEvent");
  const CarrierMethod* dk = find_method(*cls, "dispatchKeyEvent");
  CHECK(dt != nullptr && dk != nullptr);
  if (dt != nullptr && dk != nullptr) {
    CHECK(dt->code.size() == 13 && dk->code.size() == 13);
    CHECK(dt->code[6] == 0x0238);   // if-eqz 仍在（契约不变）
    CHECK(dt->code[12] == 0x020f);  // [12] 即 return v2（唯一出口）
    CHECK(dk->code[12] == 0x020f);
    CHECK(find_fixup(*dt, 13) == nullptr);  // 无探针 fixup
  }
  // 原生载体正式版同款。
  Diagnostics diags2;
  CarrierSet rel2 = build_carriers(ir, ir.module_name, nullptr, diags2,
                                   false, CarrierKind::kNative, "demo",
                                   false);
  CHECK(!diags2.has_errors());
  const CarrierClass* cls2 =
      find_class(rel2, "com/example/demo/TieDirectActivity");
  CHECK(cls2 != nullptr);
  if (cls2 == nullptr) return;
  CHECK(find_method(*cls2, "nativeOnDebugDispatchProbe") == nullptr);
  const CarrierMethod* dt2 = find_method(*cls2, "dispatchTouchEvent");
  CHECK(dt2 != nullptr);
  if (dt2 != nullptr) {
    CHECK(dt2->code.size() == 13);
    CHECK(dt2->code[12] == 0x020f);
    CHECK(find_fixup(*dt2, 13) == nullptr);
  }
}

// D-INT-80：Activity 模式下用户 onCreate 改名 onCreate$td，包装体
// 经 invoke-virtual 调它（make_synth_ir 自带空体 onCreate 覆写）。
static void test_activity_carrier_user_oncreate_renamed() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "demo");
  CHECK(!diags.has_errors());
  const CarrierClass* cls = find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(cls->super_name == "android/app/Activity");
  const CarrierMethod* user = find_method(*cls, "onCreate$td");
  CHECK(user != nullptr);
  if (user != nullptr) {
    CHECK(user->descriptor == "(Landroid/os/Bundle;)V");
    CHECK(!user->code.empty());  // 用户体实码（空体编译为 return-void）
  }
  const CarrierMethod* wrap = find_method(*cls, "onCreate");
  CHECK(wrap != nullptr);
  if (wrap != nullptr) {
    // D-INT-82：有用户体时包装体 15 码元——先 invoke-super {v1,v2}
    // onCreate（必调一次，否则 SuperNotCalledException），再
    // invoke-virtual {v1,v2} onCreate$td；S4-DBG：debug 构建默认
    // 再调一次 setupDebugSurface，共 18 码元；D-INT-96：
    // setupDebugSurface 是私有方法，须用 invoke-direct（0x1070）。
    CHECK(wrap->code.size() == 18);
    if (wrap->code.size() == 18) {
      CHECK(wrap->code[8] == 0x206f);   // invoke-super
      CHECK(wrap->code[11] == 0x206e);  // invoke-virtual
      CHECK(wrap->code[14] == 0x1070);  // invoke-direct {v1} setupDebugSurface（S4-DBG；D-INT-96）
      CHECK(wrap->code[17] == 0x000e);  // return-void
    }
    const DexRefFixup* f_sup = find_fixup(*wrap, 9);
    CHECK(f_sup != nullptr && f_sup->kind == DexRefFixup::Kind::Method &&
          f_sup->class_desc == "Landroid/app/Activity;" &&
          f_sup->name == "onCreate" &&
          f_sup->proto == "(Landroid/os/Bundle;)V");
    const DexRefFixup* f_user = find_fixup(*wrap, 12);
    CHECK(f_user != nullptr && f_user->kind == DexRefFixup::Kind::Method &&
          f_user->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_user->name == "onCreate$td" &&
          f_user->proto == "(Landroid/os/Bundle;)V");
  }
}

// D-INT-82：带 onStart/onDestroy 用户覆写的 IR（onCreate 已在
// make_synth_ir 里），用于验证三包装体有用户体时都先调一次 super。
static IrModule make_synth_ir_with_start_destroy() {
  IrModule ir = make_synth_ir();
  for (const char* name : {"onStart", "onDestroy"}) {
    IrFunction fn;
    fn.qualified_name = std::string("示例.演示.主窗口.") + name;
    fn.class_name = "示例.演示.主窗口";
    fn.is_lifecycle_override = true;
    fn.signature.return_type = void_type();
    fn.signature.has_this = true;
    fn.signature.this_type = class_type("示例.演示.主窗口");
    fn.signature.params = {};
    fn.signature.name = name;
    fn.signature.qualified_name = fn.qualified_name;
    fn.params = {IrParam{"本对象", class_type("示例.演示.主窗口"), 0}};
    fn.range = make_range(0, 20, 1);
    ir.functions.push_back(fn);
  }
  return ir;
}

// D-INT-82：onStart/onDestroy 有用户体时，包装体同样必先调一次
// super（与 onCreate 同款；旧版“用户体或 super 二选一”会漏调
// super.onStart/super.onDestroy，mCalled 检查同款崩溃）。同时验证
// 用户体内的 super 已去掉（校验项 66）且 DEX 全程自验通过。
static void test_activity_carrier_wrappers_call_super_with_user_body() {
  Diagnostics diags;
  IrModule ir = make_synth_ir_with_start_destroy();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "demo");
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  // onCreate 包装（有用户体）：18 码元，super 在 [8]、用户体在 [11]、
  // setupDebugSurface 在 [14]（S4-DBG，debug 构建默认有）。
  const CarrierMethod* on_create = find_method(*cls, "onCreate");
  CHECK(on_create != nullptr);
  if (on_create != nullptr) {
    CHECK(on_create->code.size() == 18);
    if (on_create->code.size() == 18) {
      CHECK(on_create->code[8] == 0x206f);   // invoke-super {v1,v2}
      CHECK(on_create->code[11] == 0x206e);  // invoke-virtual {v1,v2}
      CHECK(on_create->code[14] == 0x1070);  // invoke-direct {v1} setupDebugSurface（S4-DBG；D-INT-96）
      CHECK(on_create->code[17] == 0x000e);  // return-void
    }
  }
  // onStart 包装（有用户体）：12 码元，super 在 [0]、用户体在 [3]。
  const CarrierMethod* on_start = find_method(*cls, "onStart");
  CHECK(on_start != nullptr);
  if (on_start != nullptr) {
    CHECK(on_start->code.size() == 12);
    if (on_start->code.size() == 12) {
      CHECK(on_start->code[0] == 0x106f);  // invoke-super {v2}
      CHECK(on_start->code[3] == 0x106e);  // invoke-virtual {v2}
      CHECK(on_start->code[6] == 0x2053);  // iget-wide v0, v2
      CHECK(on_start->code[8] == 0x2071);  // invoke-static {v0,v1}
      CHECK(on_start->code[11] == 0x000e);  // return-void
    }
    const DexRefFixup* f_sup = find_fixup(*on_start, 1);
    CHECK(f_sup != nullptr && f_sup->kind == DexRefFixup::Kind::Method &&
          f_sup->class_desc == "Landroid/app/Activity;" &&
          f_sup->name == "onStart" && f_sup->proto == "()V");
    const DexRefFixup* f_user = find_fixup(*on_start, 4);
    CHECK(f_user != nullptr && f_user->kind == DexRefFixup::Kind::Method &&
          f_user->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_user->name == "onStart$td" && f_user->proto == "()V");
    const DexRefFixup* f_nat = find_fixup(*on_start, 9);
    CHECK(f_nat != nullptr && f_nat->name == "nativeOnStart" &&
          f_nat->proto == "(J)V");
  }
  // onDestroy 包装（有用户体）：10 码元，super 在 [0]、用户体在 [3]、
  // native 在 [6]（S4-DBG：不再先调 dismissDebugDialogs）。
  const CarrierMethod* on_destroy = find_method(*cls, "onDestroy");
  CHECK(on_destroy != nullptr);
  if (on_destroy != nullptr) {
    CHECK(on_destroy->code.size() == 10);
    if (on_destroy->code.size() == 10) {
      CHECK(on_destroy->code[0] == 0x106f);  // invoke-super {v0}
      CHECK(on_destroy->code[3] == 0x106e);  // invoke-virtual {v0}
      CHECK(on_destroy->code[6] == 0x1071);  // invoke-static {v0}
      CHECK(on_destroy->code[9] == 0x000e);  // return-void
    }
    const DexRefFixup* f_sup = find_fixup(*on_destroy, 1);
    CHECK(f_sup != nullptr && f_sup->kind == DexRefFixup::Kind::Method &&
          f_sup->class_desc == "Landroid/app/Activity;" &&
          f_sup->name == "onDestroy" && f_sup->proto == "()V");
    const DexRefFixup* f_user = find_fixup(*on_destroy, 4);
    CHECK(f_user != nullptr && f_user->kind == DexRefFixup::Kind::Method &&
          f_user->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_user->name == "onDestroy$td" && f_user->proto == "()V");
    const DexRefFixup* f_nat = find_fixup(*on_destroy, 7);
    CHECK(f_nat != nullptr && f_nat->name == "nativeOnDestroy" &&
          f_nat->proto == "(Landroid/app/Activity;)V");
  }
  // 三用户体存在且体内无 invoke-super（super 已由包装体调，校验项 66）。
  for (const char* td : {"onCreate$td", "onStart$td", "onDestroy$td"}) {
    const CarrierMethod* user = find_method(*cls, td);
    CHECK(user != nullptr);
    if (user == nullptr) continue;
    for (uint16_t u : user->code) {
      uint16_t op = static_cast<uint16_t>(u & 0xFF);
      CHECK(op != 0x6f && op != 0x75);
    }
  }
  // 全程出 DEX 且自验通过。
  {
    Diagnostics d2;
    DexBackend backend(ir, nullptr, d2);
    backend.set_package("com.example.demo");
    backend.set_carrier_kind(CarrierKind::kActivity);
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!d2.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "含三用户体的 DEX 须通过校验");
    }
  }
}

// D-INT-80：Activity 模式下改名让位的用户体 onCreate$td 不是平台
// 覆写——平台里本就没有该名方法，平台核对须跳过它（否则 BND-134
// 挡住整个 webview-demo 构建）；包装体 onCreate 仍须核对通过。
static void test_platform_verification_skips_td_renamed() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();  // 自带空体 onCreate 覆写 → 改名 onCreate$td
  BindingTable bindings;
  add_platform_class(bindings, "java/lang/Object", "", {},
                     {parsed_method("<init>", "()V")});
  add_platform_class(bindings, "android/app/Activity", "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onCreate", "(Landroid/os/Bundle;)V"),
                      parsed_method("onStart", "()V"),
                      parsed_method("onDestroy", "()V"),
                      parsed_method("dispatchTouchEvent",
                                    "(Landroid/view/MotionEvent;)Z"),
                      parsed_method("dispatchKeyEvent",
                                    "(Landroid/view/KeyEvent;)Z"),
                      parsed_method("onRequestPermissionsResult",
                                    "(I[Ljava/lang/String;[I)V"),
                      parsed_method("onActivityResult",
                                    "(IILandroid/content/Intent;)V")});
  add_platform_class(bindings, "android/app/NativeActivity",
                     "android/app/Activity", {},
                     {parsed_method("<init>", "()V")});
  // D-INT-99：debug 构建的载体实现两接口（点按/帧回调），平台
  // 核对须在表里找得到它们，否则整类被擦除（insets 接口已随
  // D-INT-99 一并去掉）。S4-DBG：再加第三接口 SurfaceHolder$Callback。
  {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0201;  // PUBLIC|INTERFACE
    pc.major = 52;
    pc.sha256 = "test-platform-iface-dbg";
    SourceRef src;
    src.package_path = "test.jar";
    src.major = 52;
    pc.binary_name = "android/view/View$OnClickListener";
    pc.methods = {parsed_method("onClick", "(Landroid/view/View;)V")};
    src.entry_path = pc.binary_name + ".class";
    bindings.AddParsedClass(pc, src, opts, d);
    pc.binary_name = "android/view/Choreographer$FrameCallback";
    pc.methods = {parsed_method("doFrame", "(J)V")};
    src.entry_path = pc.binary_name + ".class";
    bindings.AddParsedClass(pc, src, opts, d);
    // S4-DBG：第三 debug 接口（SurfaceHolder$Callback 三回调）。
    pc.binary_name = "android/view/SurfaceHolder$Callback";
    pc.methods = {parsed_method("surfaceCreated",
                                "(Landroid/view/SurfaceHolder;)V"),
                  parsed_method("surfaceChanged",
                                "(Landroid/view/SurfaceHolder;III)V"),
                  parsed_method("surfaceDestroyed",
                                "(Landroid/view/SurfaceHolder;)V")};
    src.entry_path = pc.binary_name + ".class";
    bindings.AddParsedClass(pc, src, opts, d);
  }
  // D-75 H4：Activity 载体实现 java/lang/Runnable（run()V），
  // 平台核对按接口查 run()，表里须有，否则整类被擦除。
  {
    Diagnostics d;
    BindingOptions opts;
    ParsedClass pc;
    pc.super_name = "java/lang/Object";
    pc.access_flags = 0x0201;  // PUBLIC|INTERFACE
    pc.major = 52;
    pc.sha256 = "test-platform-iface-d75";
    SourceRef src;
    src.package_path = "test.jar";
    src.major = 52;
    pc.binary_name = "java/lang/Runnable";
    pc.methods = {parsed_method("run", "()V")};
    src.entry_path = pc.binary_name + ".class";
    bindings.AddParsedClass(pc, src, opts, d);
  }
  CarrierSet set = build_carriers(ir, ir.module_name, &bindings, diags,
                                  false, CarrierKind::kActivity, "demo");
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(find_method(*cls, "onCreate$td") != nullptr);
  CHECK(find_method(*cls, "onCreate") != nullptr);
}

// ---- S4-CF-N2/N3 (a)：原生窗口载体 onCreate 包装 + 仅 onCreate 改名 ----

// 包装体指令序列逐项对照（有用户体）：super → getWindow →
// takeSurface(null) → takeInputQueue(null) → 用户体 → return。
// 寄存器布局按 DEX ins 规则（D-84）：v0=Window、v1=null 常量、
// v2=this(p0)、v3=Bundle(p1)。S4-CF-N4 (b)：takeInputQueue 三码元
// 在 takeSurface 之后（码元 11–13），用户体后移至 14–16。
static void test_native_carrier_oncreate_wrapper_cf1() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();  // 自带空体 onCreate 覆写 → 改名 onCreate$td
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(cls->super_name == "android/app/NativeActivity");
  const CarrierMethod* wrap = find_method(*cls, "onCreate");
  CHECK(wrap != nullptr);
  if (wrap != nullptr) {
    CHECK(wrap->descriptor == "(Landroid/os/Bundle;)V");
    CHECK(wrap->access_flags == 0x1);  // PUBLIC 覆写
    CHECK(wrap->registers_size == 4);
    CHECK(wrap->ins_size == 2);
    CHECK(wrap->outs_size == 2);
    CHECK(wrap->code.size() == 21);  // S4-DBG：用户体之后调 setupDebugSurface（+3）
    if (wrap->code.size() == 21) {
      CHECK(wrap->code[0] == 0x206f);   // invoke-super {v2,v3} onCreate
      CHECK(wrap->code[2] == 0x0032);   // unit2 {v2,v3}
      CHECK(wrap->code[3] == 0x106e);   // invoke-virtual {v2} getWindow
      CHECK(wrap->code[5] == 0x0002);   // unit2 {v2}
      CHECK(wrap->code[6] == 0x000c);   // move-result-object v0
      CHECK(wrap->code[7] == 0x0112);   // const/4 v1, 0
      CHECK(wrap->code[8] == 0x206e);   // invoke-virtual {v0,v1} takeSurface
      CHECK(wrap->code[10] == 0x0010);  // unit2 {v0,v1}
      CHECK(wrap->code[11] == 0x206e);  // invoke-virtual {v0,v1} takeInputQueue（S4-CF-N4 (b)）
      CHECK(wrap->code[13] == 0x0010);  // unit2 {v0,v1}
      CHECK(wrap->code[14] == 0x206e);  // invoke-virtual {v2,v3} onCreate$td
      CHECK(wrap->code[16] == 0x0032);  // unit2 {v2,v3}
      CHECK(wrap->code[17] == 0x1070);  // invoke-direct {v2} setupDebugSurface（S4-DBG，私有方法）
      CHECK(wrap->code[19] == 0x0002);  // unit2 {v2}
      CHECK(wrap->code[20] == 0x000e);  // return-void
    }
    CHECK(wrap->ref_fixups.size() == 6);
    const DexRefFixup* f_sup = find_fixup(*wrap, 1);
    CHECK(f_sup != nullptr && f_sup->kind == DexRefFixup::Kind::Method &&
          f_sup->class_desc == "Landroid/app/NativeActivity;" &&
          f_sup->name == "onCreate" &&
          f_sup->proto == "(Landroid/os/Bundle;)V");
    const DexRefFixup* f_win = find_fixup(*wrap, 4);
    CHECK(f_win != nullptr && f_win->kind == DexRefFixup::Kind::Method &&
          f_win->class_desc == "Landroid/app/Activity;" &&
          f_win->name == "getWindow" &&
          f_win->proto == "()Landroid/view/Window;");
    const DexRefFixup* f_take = find_fixup(*wrap, 9);
    CHECK(f_take != nullptr && f_take->kind == DexRefFixup::Kind::Method &&
          f_take->class_desc == "Landroid/view/Window;" &&
          f_take->name == "takeSurface" &&
          f_take->proto == "(Landroid/view/SurfaceHolder$Callback2;)V");
    const DexRefFixup* f_input = find_fixup(*wrap, 12);
    CHECK(f_input != nullptr && f_input->kind == DexRefFixup::Kind::Method &&
          f_input->class_desc == "Landroid/view/Window;" &&
          f_input->name == "takeInputQueue" &&
          f_input->proto == "(Landroid/view/InputQueue$Callback;)V");
    const DexRefFixup* f_user = find_fixup(*wrap, 15);
    CHECK(f_user != nullptr && f_user->kind == DexRefFixup::Kind::Method &&
          f_user->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_user->name == "onCreate$td" &&
          f_user->proto == "(Landroid/os/Bundle;)V");
    const DexRefFixup* f_dbg = find_fixup(*wrap, 18);
    CHECK(f_dbg != nullptr && f_dbg->kind == DexRefFixup::Kind::Method &&
          f_dbg->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_dbg->name == "setupDebugSurface" && f_dbg->proto == "()V");
  }
  // 用户体已改名 onCreate$td（S4-CF-N3），体内无 invoke-super。
  const CarrierMethod* user = find_method(*cls, "onCreate$td");
  CHECK(user != nullptr);
  if (user != nullptr) {
    CHECK(user->descriptor == "(Landroid/os/Bundle;)V");
    for (uint16_t u : user->code) {
      uint16_t op = static_cast<uint16_t>(u & 0xFF);
      CHECK(op != 0x6f && op != 0x75);
    }
  }
  // 新方法引用进表：takeSurface 方法引用与 SurfaceHolder$Callback2 类型
  // 均在排表结果里（`$` 嵌套类描述符进表，与既有
  // WindowManager$LayoutParams 同款形态）。
  {
    DexRefTables tables = build_ref_tables(set, diags);
    CHECK(!diags.has_errors());
    CHECK(tables.method_index("Landroid/view/Window;", "takeSurface",
                              "(Landroid/view/SurfaceHolder$Callback2;)V") >= 0);
    CHECK(tables.type_index("Landroid/view/SurfaceHolder$Callback2;") >= 0);
    CHECK(tables.method_index("Landroid/app/NativeActivity;", "onCreate",
                              "(Landroid/os/Bundle;)V") >= 0);
  }
  // 全程出 DEX 且自验通过。
  {
    Diagnostics d2;
    DexBackend backend(ir, nullptr, d2);
    backend.set_package("com.example.demo");
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!d2.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "原生 onCreate 包装 DEX 须通过校验");
    }
  }
}

// 无用户体时包装体 18 码元：super → getWindow → takeSurface(null)
// → takeInputQueue(null) → setupDebugSurface（S4-DBG）→ return
// （无 onCreate$td 调用、无该 fixup）。
static void test_native_carrier_oncreate_wrapper_no_user_body_cf1() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  const CarrierMethod* wrap = find_method(*cls, "onCreate");
  CHECK(wrap != nullptr);
  if (wrap != nullptr) {
    CHECK(wrap->code.size() == 18);
    if (wrap->code.size() == 18) {
      CHECK(wrap->code[0] == 0x206f);   // invoke-super {v2,v3}
      CHECK(wrap->code[3] == 0x106e);   // invoke-virtual {v2} getWindow
      CHECK(wrap->code[6] == 0x000c);   // move-result-object v0
      CHECK(wrap->code[7] == 0x0112);   // const/4 v1, 0
      CHECK(wrap->code[8] == 0x206e);   // invoke-virtual {v0,v1} takeSurface
      CHECK(wrap->code[11] == 0x206e);  // invoke-virtual {v0,v1} takeInputQueue（S4-CF-N4 (b)）
      CHECK(wrap->code[13] == 0x0010);  // unit2 {v0,v1}
      CHECK(wrap->code[14] == 0x1070);  // invoke-direct {v2} setupDebugSurface（S4-DBG）
      CHECK(wrap->code[16] == 0x0002);  // unit2 {v2}
      CHECK(wrap->code[17] == 0x000e);  // return-void
    }
    CHECK(wrap->ref_fixups.size() == 5);
    const DexRefFixup* f_dbg = find_fixup(*wrap, 15);
    CHECK(f_dbg != nullptr && f_dbg->kind == DexRefFixup::Kind::Method &&
          f_dbg->class_desc == "Lcom/example/demo/TieDirectActivity;" &&
          f_dbg->name == "setupDebugSurface" && f_dbg->proto == "()V");
  }
  CHECK(find_method(*cls, "onCreate$td") == nullptr);
}

// S4-CF-N3 对照：原生模式下 onStart/onDestroy 不改名（无包装体，
// 改名即丢用户体，设计稿 §10 风险 3）——仍实码覆写；仅 onCreate
// 改名。
static void test_native_carrier_start_destroy_not_renamed_cf1() {
  Diagnostics diags;
  IrModule ir = make_synth_ir_with_start_destroy();
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(find_method(*cls, "onCreate$td") != nullptr);
  CHECK(find_method(*cls, "onCreate") != nullptr);  // 包装体
  for (const char* name : {"onStart", "onDestroy"}) {
    const CarrierMethod* m = find_method(*cls, name);
    CHECK(m != nullptr);
    if (m != nullptr) CHECK(!m->code.empty());  // 用户体仍实码覆写
    std::string td = std::string(name) + "$td";
    CHECK(find_method(*cls, td) == nullptr);
  }
}

// 给 onCreate 体加 super.onCreate 调用（code-a-demo 形态：
// 首句 super.onCreate，再调 setTitle）。
static void add_super_oncreate_call(IrModule& ir) {
  for (IrFunction& fn : ir.functions) {
    if (!fn.is_lifecycle_override) continue;
    IrBasicBlock bb;
    bb.id = 0;
    IrInstruction call;
    call.op = IrOp::CallSuper;
    call.symbol = "onCreate";
    IrValue this_val;
    this_val.kind = IrValue::Kind::Param;
    this_val.id = 0;
    this_val.type = class_type("示例.演示.主窗口");
    IrValue arg_val;
    arg_val.kind = IrValue::Kind::Param;
    arg_val.id = 1;
    arg_val.type = class_type("android/os/Bundle");
    call.operands = {this_val, arg_val};
    call.signature.return_type = void_type();
    call.signature.params = {class_type("android/os/Bundle")};
    call.has_signature = true;
    call.range = make_range(0, 20, 1);
    bb.instructions.push_back(call);
    IrInstruction ret;
    ret.op = IrOp::Return;
    ret.range = make_range(0, 20, 1);
    bb.instructions.push_back(ret);
    fn.blocks.push_back(bb);
  }
}

// S4-CF-N3：原生模式下改名后用户体内的 super 调用同样须去掉
// （校验项 66；否则第二次 NativeActivity.onCreate 重注册
// takeSurface(this)、抵消修复，设计稿 §3.3）。
static void test_native_carrier_td_super_call_stripped_cf1() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  add_super_oncreate_call(ir);
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  const CarrierMethod* user = find_method(*cls, "onCreate$td");
  CHECK(user != nullptr);
  if (user == nullptr) return;
  for (const DexRefFixup& f : user->ref_fixups) CHECK(f.name != "onCreate");
  for (uint16_t u : user->code) {
    uint16_t op = static_cast<uint16_t>(u & 0xFF);
    CHECK(op != 0x6f && op != 0x75);
  }
  CHECK(!user->code.empty());
  if (!user->code.empty()) CHECK(user->code.back() == 0x000e);
  {
    Diagnostics d2;
    DexBackend backend(ir, nullptr, d2);
    backend.set_package("com.example.demo");
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!d2.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "原生去 super 后的 DEX 须通过校验（含项 66）");
    }
  }
}

// 负面对照（D-INT-105 同款“新增检查须旧工件失败、新工件通过”）：
// 同一 takeSurface 引用断言在 Activity 载体上须为假——Activity
// 包装不调 takeSurface；若本断言在两载体上都真，检查不敏感。
static void test_take_surface_ref_native_only_cf1() {
  auto has_take_surface = [](const CarrierSet& set) {
    Diagnostics d;
    DexRefTables tables = build_ref_tables(set, d);
    if (d.has_errors()) return false;
    if (tables.method_index("Landroid/view/Window;", "takeSurface",
                            "(Landroid/view/SurfaceHolder$Callback2;)V") < 0)
      return false;
    for (const std::string& s : tables.strings)
      if (s == "takeSurface") return true;
    return false;
  };
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    CHECK(has_take_surface(set));  // 新工件：原生载体含 takeSurface 引用
  }
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity, "demo");
    CHECK(!diags.has_errors());
    CHECK(!has_take_surface(set));  // 旧形态：Activity 载体无此引用
  }
}

// D-INT-111：takeSurface 方法引用的参数类型须恰为
// SurfaceHolder$Callback2（探针 DEX 形态，真机已证）。CF-1 初版写
// 成 Window$Callback2，ART 启动即报 NoSuchMethodError（公开
// android.jar 无此 @hide 方法，主机校验拦不住）。本测试钉住完整
// 引用字符串，并断言错误形态在排表结果里不存在——把引用改回
// Window$Callback2 时两处同时失败（负面对照）。
static void test_take_surface_ref_exact_dint111() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();  // 自带空体 onCreate 覆写 → 改名 onCreate$td
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  const CarrierMethod* wrap = find_method(*cls, "onCreate");
  CHECK(wrap != nullptr);
  if (wrap != nullptr) {
    const DexRefFixup* f_take = find_fixup(*wrap, 9);
    CHECK(f_take != nullptr);
    if (f_take != nullptr) {
      std::string ref = f_take->class_desc + "." + f_take->name + ":" +
                        f_take->proto;
      CHECK(ref == "Landroid/view/Window;.takeSurface:"
                   "(Landroid/view/SurfaceHolder$Callback2;)V");
    }
  }
  DexRefTables tables = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  CHECK(tables.method_index("Landroid/view/Window;", "takeSurface",
                            "(Landroid/view/SurfaceHolder$Callback2;)V") >= 0);
  CHECK(tables.type_index("Landroid/view/SurfaceHolder$Callback2;") >= 0);
  // 负面对照：错误形态须不存在。
  CHECK(tables.method_index("Landroid/view/Window;", "takeSurface",
                            "(Landroid/view/Window$Callback2;)V") < 0);
  CHECK(tables.type_index("Landroid/view/Window$Callback2;") < 0);
}

// S4-CF-N4 (b)：takeInputQueue 方法引用须恰为
// (Landroid/view/InputQueue$Callback;)V（探针 android.jar 经 javac 17
// + D8 + dexdump 独立核对，与 D-INT-111 同款教训——不得凭方法名推测
// 嵌套类归属）；原生载体须含 dispatchTouchEvent/dispatchKeyEvent
// 覆写（super 目标为 NativeActivity）与两个 native 声明；(a) 的
// takeSurface 引用保持在 takeInputQueue 之前。
static void test_take_input_queue_ref_exact_cf4() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();  // 自带空体 onCreate 覆写 → 改名 onCreate$td
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(cls->super_name == "android/app/NativeActivity");
  const CarrierMethod* wrap = find_method(*cls, "onCreate");
  CHECK(wrap != nullptr);
  if (wrap != nullptr) {
    const DexRefFixup* f_in = find_fixup(*wrap, 12);
    CHECK(f_in != nullptr);
    if (f_in != nullptr) {
      std::string ref = f_in->class_desc + "." + f_in->name + ":" +
                        f_in->proto;
      CHECK(ref == "Landroid/view/Window;.takeInputQueue:"
                   "(Landroid/view/InputQueue$Callback;)V");
    }
    const DexRefFixup* f_take = find_fixup(*wrap, 9);
    CHECK(f_take != nullptr && f_take->name == "takeSurface");
  }
  DexRefTables tables = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  CHECK(tables.method_index("Landroid/view/Window;", "takeInputQueue",
                            "(Landroid/view/InputQueue$Callback;)V") >= 0);
  CHECK(tables.type_index("Landroid/view/InputQueue$Callback;") >= 0);
  // 负面对照：错误形态须不存在（把参数改成 Window$Callback 时本处失败）。
  CHECK(tables.method_index("Landroid/view/Window;", "takeInputQueue",
                            "(Landroid/view/Window$Callback;)V") < 0);
  CHECK(tables.type_index("Landroid/view/Window$Callback;") < 0);
  // dispatch 覆写：与 Activity 载体同形（D-INT-81 寄存器布局），
  // 但 super 目标是 NativeActivity（设计稿 §4.1）。
  for (const char* name : {"dispatchTouchEvent", "dispatchKeyEvent"}) {
    const CarrierMethod* d = find_method(*cls, name);
    CHECK(d != nullptr);
    if (d == nullptr) continue;
    CHECK(d->descriptor ==
          (std::string(name) == "dispatchTouchEvent"
               ? "(Landroid/view/MotionEvent;)Z"
               : "(Landroid/view/KeyEvent;)Z"));
    CHECK(d->access_flags == 0x1);  // PUBLIC 覆写
    CHECK(d->registers_size == 5 && d->ins_size == 2 && d->outs_size == 3);
    // D-INT-115：触摸 16 码元（+ 探针 invoke/占位/regs/return），
    // 按键 13 码元不变。
    CHECK(d->code.size() ==
          (std::string(name) == "dispatchTouchEvent" ? 16u : 13u));
    const DexRefFixup* f_sup = find_fixup(*d, 9);
    CHECK(f_sup != nullptr &&
          f_sup->class_desc == "Landroid/app/NativeActivity;" &&
          f_sup->name == name);
  }
  // native 声明：0x109（PUBLIC|STATIC|NATIVE），无 code。
  const CarrierMethod* nt = find_method(*cls, "nativeOnTouchEvent");
  const CarrierMethod* nk = find_method(*cls, "nativeOnKeyEvent");
  CHECK(nt != nullptr && nk != nullptr);
  if (nt != nullptr) {
    CHECK(nt->descriptor == "(JLandroid/view/MotionEvent;)Z");
    CHECK(nt->access_flags == 0x109);
    CHECK(nt->code.empty());
  }
  if (nk != nullptr) {
    CHECK(nk->descriptor == "(JLandroid/view/KeyEvent;)Z");
    CHECK(nk->access_flags == 0x109);
    CHECK(nk->code.empty());
  }
  // 全程出 DEX 且自验通过（dispatch 体与 (a) 的 takeSurface 包装共存）。
  {
    Diagnostics d2;
    DexBackend backend(ir, nullptr, d2);
    backend.set_package("com.example.demo");
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!d2.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "原生 (b) 载体 DEX 须通过校验");
    }
  }
}

// CF-1 项 3：verify_carrier_platform 放行核实——原生 onCreate
// 包装是 public 覆写（平台链 NativeActivity → Activity 有
// onCreate），onCreate$td 已由既有 `$td` 规则跳过，takeSurface
// 只是代码引用、不在声明方法核对之列；故不补豁免。本测试以完整
// 平台表建原生载体：无 BND-134、类不被擦除。
// D-INT-113：setupDebugSurface 里 setFormat 的接收者须是 SurfaceHolder
// （getHolder() 的返回值），不是 SurfaceView——SurfaceView 无 setFormat
// 方法，写错致真机启动即报 NoSuchMethodError（与 D-INT-111 同类教训：
// javap 能查到的须以 javap 为准，主机校验不查方法引用、拦不住）。
// 本测试扫描缎带/面板两处引用：SurfaceHolder.setFormat 恰 2 处、
// SurfaceView.setFormat 0 处；排表层同样钉死。
static void test_set_format_holder_ref_dint113() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕"});
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity,
                                  "webviewdemo", true);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  const CarrierMethod* setup = find_method(*cls, "setupDebugSurface");
  CHECK(setup != nullptr);
  if (setup != nullptr) {
    int holder_fmt = 0, view_fmt = 0, other_fmt = 0;
    for (const DexRefFixup& f : setup->ref_fixups) {
      if (f.kind == DexRefFixup::Kind::Method && f.name == "setFormat") {
        std::string ref = f.class_desc + "." + f.name + ":" + f.proto;
        if (ref == "Landroid/view/SurfaceHolder;.setFormat:(I)V")
          ++holder_fmt;
        else if (ref == "Landroid/view/SurfaceView;.setFormat:(I)V")
          ++view_fmt;
        else
          ++other_fmt;
      }
    }
    CHECK(holder_fmt == 2);  // 缎带 + 面板，各一处
    CHECK(view_fmt == 0);    // 错误形态须不存在
    CHECK(other_fmt == 0);   // setFormat 不得有第三种形态
  }
  DexRefTables tables = build_ref_tables(set, diags);
  CHECK(!diags.has_errors());
  CHECK(tables.method_index("Landroid/view/SurfaceHolder;", "setFormat",
                            "(I)V") >= 0);
  // 负面对照：错误形态须不存在（把接收者改回 SurfaceView 时本处失败）。
  CHECK(tables.method_index("Landroid/view/SurfaceView;", "setFormat",
                            "(I)V") < 0);
}

static void test_platform_verification_native_oncreate_cf1() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();  // 自带 onCreate 覆写 → 改名 onCreate$td
  BindingTable bindings;
  add_platform_class(bindings, "java/lang/Object", "", {},
                     {parsed_method("<init>", "()V")});
  add_platform_class(bindings, "android/app/Activity", "java/lang/Object", {},
                     {parsed_method("<init>", "()V"),
                      parsed_method("onCreate", "(Landroid/os/Bundle;)V"),
                      // S4-CF-N4 (b)：原生载体 dispatch 覆写须经链
                      // 在 Activity 表里找得到（见 make_platform_bindings）。
                      parsed_method("dispatchTouchEvent",
                                    "(Landroid/view/MotionEvent;)Z"),
                      parsed_method("dispatchKeyEvent",
                                    "(Landroid/view/KeyEvent;)Z"),
                      parsed_method("onRequestPermissionsResult",
                                    "(I[Ljava/lang/String;[I)V"),
                      parsed_method("onActivityResult",
                                    "(IILandroid/content/Intent;)V")});
  add_platform_class(bindings, "android/app/NativeActivity",
                     "android/app/Activity", {},
                     {parsed_method("<init>", "()V")});
  // S4-DBG：原生载体也实现 SurfaceHolder$Callback（两载体共用
  // debug 块），表里须有，否则整类被擦除。
  add_platform_iface_dbg_surface_holder(bindings);
  add_platform_ifaces_dbg_click_frame(bindings);
  CarrierSet set = build_carriers(ir, ir.module_name, &bindings, diags);
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  CHECK(find_method(*cls, "onCreate") != nullptr);    // 包装体通过核对
  CHECK(find_method(*cls, "onCreate$td") != nullptr);  // 用户体（跳过核对）
}

// D-INT-80：Activity 载体经 DexBackend 全程出 DEX 且自验通过
// （fixup 全解析、分支偏移与字符串引用合法）。
static void test_activity_carrier_dex_verifies() {
  Diagnostics diags;
  IrModule ir = make_ir({"申请权限完毕"});
  DexBackend backend(ir, nullptr, diags);
  backend.set_package("com.example.demo");
  backend.set_carrier_kind(CarrierKind::kActivity);
  backend.set_so_name("demo");
  DexFile dex = backend.emit_dex();
  CHECK(!diags.has_errors());
  CHECK(!dex.bytes.empty());
  CHECK(dex.method_ref_count > 0);
}

// D-INT-80：Activity 模式下改名用户体内的 super.<名> 调用须去掉——
// invoke-super 要求调用方与目标同名同 proto（校验项 66，ART 本身
// 亦然），onCreate$td 并不覆写 onCreate；包装体已在用户体之前恰好
// 调一次 super.onCreate，故去掉是语义保持的。webview-demo 准备界
// 面 @code 块即此形态（首句 super.onCreate）。
static void test_activity_carrier_td_super_call_stripped() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();
  // 给 onCreate 体加 super.onCreate 调用 + return。
  for (IrFunction& fn : ir.functions) {
    if (!fn.is_lifecycle_override) continue;
    IrBasicBlock bb;
    bb.id = 0;
    IrInstruction call;
    call.op = IrOp::CallSuper;
    call.symbol = "onCreate";
    IrValue this_val;
    this_val.kind = IrValue::Kind::Param;
    this_val.id = 0;
    this_val.type = class_type("示例.演示.主窗口");
    IrValue arg_val;
    arg_val.kind = IrValue::Kind::Param;
    arg_val.id = 1;
    arg_val.type = class_type("android/os/Bundle");
    call.operands = {this_val, arg_val};
    call.signature.return_type = void_type();
    call.signature.params = {class_type("android/os/Bundle")};
    call.has_signature = true;
    call.range = make_range(0, 20, 1);
    bb.instructions.push_back(call);
    IrInstruction ret;
    ret.op = IrOp::Return;
    ret.range = make_range(0, 20, 1);
    bb.instructions.push_back(ret);
    fn.blocks.push_back(bb);
  }
  CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                  false, CarrierKind::kActivity, "demo");
  CHECK(!diags.has_errors());
  const CarrierClass* cls =
      find_class(set, "com/example/demo/TieDirectActivity");
  CHECK(cls != nullptr);
  if (cls == nullptr) return;
  const CarrierMethod* user = find_method(*cls, "onCreate$td");
  CHECK(user != nullptr);
  if (user == nullptr) return;
  // 用户体内不得有指向 onCreate 的方法引用（super 调用已去掉）；
  // 且不得含 invoke-super（0x6f/0x75）指令；体以 return-void 结尾。
  // （注：块结构体编译后体前会多一条 goto/16 跳向返回块，故不对
  // code.size() 作精确断言。）
  for (const DexRefFixup& f : user->ref_fixups) CHECK(f.name != "onCreate");
  for (uint16_t u : user->code) {
    uint16_t op = static_cast<uint16_t>(u & 0xFF);
    CHECK(op != 0x6f && op != 0x75);
  }
  CHECK(!user->code.empty());
  if (!user->code.empty()) CHECK(user->code.back() == 0x000e);
  // 全程出 DEX 且自验通过（项 66 不再触发）。
  {
    Diagnostics d2;
    DexBackend backend(ir, nullptr, d2);
    backend.set_package("com.example.demo");
    backend.set_carrier_kind(CarrierKind::kActivity);
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!d2.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "去 super 后的 DEX 须通过校验（含项 66）");
    }
  }
}

// D-INT-80：Activity 模式下用户 onCreate 改名 onCreate$td 后的 DEX
// 全程须通过发射器自验项 64 与校验器项 133（$td 是合法合成形态）。
static void test_activity_carrier_td_dex_verifies() {
  Diagnostics diags;
  IrModule ir = make_synth_ir();  // 自带空体 onCreate 覆写 → 改名 onCreate$td
  DexBackend backend(ir, nullptr, diags);
  backend.set_package("com.example.demo");
  backend.set_carrier_kind(CarrierKind::kActivity);
  backend.set_so_name("demo");
  DexFile dex = backend.emit_dex();
  CHECK(!diags.has_errors());
  CHECK(!dex.bytes.empty());
  if (dex.bytes.empty()) return;
  Diagnostics vdiags;
  CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
            "含 onCreate$td 的 DEX 须通过校验器项 133");
}

// D-INT-95：debug 标识——正式版构建（debug_build=false）不生成
// setupDebugSurface，onCreate 不调它，字符串表里无 "debug"/"DEBUG"；
// S4-DBG：原生窗口载体 debug 构建亦含缎带（两载体共用 debug 块，
// SurfaceView 形态）；debug 构建的 Activity 载体字符串表里有含
// "debug" 的方法名（白字 DEBUG 已移进 native 位图字体，DEX 里不
// 再有 "DEBUG" 字面；D-INT-97 的旧口径已废弃）。
static void test_debug_badge_release_and_native() {
  // 正式版 Activity 载体：无标识方法，onCreate 回到旧形态。
  // S4-DBG：setupDebugSurface 亦不存在；正式版 DEX 字符串表里
  // 无 "debug"（大小写不敏感）——白字 DEBUG 已移进 native 位图
  // 字体，DEX 里不再有 "DEBUG" 字面。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity,
                                    "webviewdemo", false);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      CHECK(find_method(*cls, "setupDebugSurface") == nullptr);
      // S4-DBG：正式版亦不生成回调方法、surface 回调与 debug
      // 接口/字段（onApplyWindowInsets 在 D-INT-99 已删，正式版
      // 与 debug 版均无）。
      CHECK(find_method(*cls, "onClick") == nullptr);
      CHECK(find_method(*cls, "doFrame") == nullptr);
      CHECK(find_method(*cls, "surfaceCreated") == nullptr);
      CHECK(find_method(*cls, "surfaceChanged") == nullptr);
      CHECK(find_method(*cls, "surfaceDestroyed") == nullptr);
      CHECK(find_method(*cls, "onApplyWindowInsets") == nullptr);
      CHECK(find_method(*cls, "dismissDebugDialogs") == nullptr);
      CHECK(find_method(*cls, "nativeOnDebugSetup") == nullptr);
      CHECK(find_method(*cls, "nativeOnDebugToggle") == nullptr);
      // D-75 H4：正式版亦含唤醒接线（不依赖 debug 标识的接口与
      // 方法）：唯一接口即 Runnable，run/nativeOnUiResume/
      // __td_ui_handler 均在。
      CHECK(cls->interfaces.size() == 1);
      CHECK(std::find(cls->interfaces.begin(), cls->interfaces.end(),
                      "java/lang/Runnable") != cls->interfaces.end());
      CHECK(find_method(*cls, "run") != nullptr);
      CHECK(find_method(*cls, "nativeOnUiResume") != nullptr);
      bool has_ui_handler = false;
      for (const CarrierField& f : cls->fields)
        if (f.name == "__td_ui_handler" &&
            f.type == "Landroid/os/Handler;" && f.access_flags == 0x2)
          has_ui_handler = true;
      CHECK(has_ui_handler);
      for (const CarrierField& f : cls->fields)
        CHECK(f.name.rfind("__td_dbg_", 0) != 0);
      CHECK(cls->methods.size() == 18);  // 第 4 阶段 C13：+ nativeOnTaskEvent；D-75 H4：+ nativeOnUiResume + run
      const CarrierMethod* on_create = find_method(*cls, "onCreate");
      CHECK(on_create != nullptr);
      if (on_create != nullptr) {
        CHECK(on_create->code.size() == 12);
        if (on_create->code.size() == 12) {
          CHECK(on_create->code[11] == 0x000e);  // return-void
        }
        CHECK(on_create->ref_fixups.size() == 4);
        CHECK(find_fixup(*on_create, 12) == nullptr);
      }
      DexRefTables tables = build_ref_tables(set, diags);
      CHECK(!diags.has_errors());
      // 正式版 DEX 字符串表里无 "debug"（大小写不敏感）——方法名
      // setupDebugSurface / nativeOnDebug* 均不存在；字面 "DEBUG"
      // 已移进 native 位图字体，不在 DEX 字符串表里。
      bool has_debug = false;
      for (const std::string& s : tables.strings)
        if (s.find("debug") != std::string::npos ||
            s.find("DEBUG") != std::string::npos)
          has_debug = true;
      CHECK(!has_debug);
    }
  }
  // debug 构建的 Activity 载体：方法名里有 "Debug"
  // （setupDebugSurface / nativeOnDebug*）。注意：build_ref_tables
  // 的字符串表不含方法名（旧 "DEBUG" 字面是 const-string 常量才进
  // 表；白字 DEBUG 已移进 native 位图字体），故须直接查方法名。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity,
                                    "webviewdemo", true);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    bool has_debug = false;
    if (cls != nullptr) {
      for (const CarrierMethod& m : cls->methods)
        if (m.name.find("Debug") != std::string::npos) has_debug = true;
    }
    CHECK(has_debug);
  }
  // 原生窗口载体（debug 构建）：S4-DBG 起含缎带（两载体共用
  // debug 块）；S4-CF-N2 (a) 起有 onCreate 包装（takeSurface，
  // 体见 CF-1 单测）。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      CHECK(find_method(*cls, "setupDebugSurface") != nullptr);
      CHECK(find_method(*cls, "onClick") != nullptr);
      CHECK(find_method(*cls, "doFrame") != nullptr);
      CHECK(find_method(*cls, "surfaceCreated") != nullptr);
      CHECK(find_method(*cls, "surfaceChanged") != nullptr);
      CHECK(find_method(*cls, "surfaceDestroyed") != nullptr);
      CHECK(find_method(*cls, "drawDebugRibbon") != nullptr);  // S4-SF
      CHECK(find_method(*cls, "drawDebugPanel") != nullptr);    // S4-SF
      CHECK(find_method(*cls, "nativeOnDebugLog") != nullptr);  // S4-SF
      CHECK(find_method(*cls, "nativeOnDebugSetup") == nullptr);  // S4-SF
      CHECK(find_method(*cls, "nativeOnDebugToggle") == nullptr);  // S4-SF
      CHECK(find_method(*cls, "onCreate") != nullptr);
      CHECK(cls->methods.size() == 21);  // D-INT-115：24 → 25（+ 1 dispatch 探针 native 声明）；S4-SF：25 → 21（− 7 + 1 + 2）
      CHECK(cls->fields.size() == 26);  // mNativeHandle + 25 debug 字段
      CHECK(cls->interfaces.size() == 3);  // 点按 + 帧回调 + surface 回调
      // D-75 H4：原生窗口载体反向断言——无 Runnable、无 run、无
      // nativeOnUiResume、无 __td_ui_handler（唤醒接线只在 Activity
      // 载体上；NativeActivity 路径已有 eventfd 唤醒，不动）。
      CHECK(std::find(cls->interfaces.begin(), cls->interfaces.end(),
                      "java/lang/Runnable") == cls->interfaces.end());
      CHECK(find_method(*cls, "run") == nullptr);
      CHECK(find_method(*cls, "nativeOnUiResume") == nullptr);
      for (const CarrierField& f : cls->fields)
        CHECK(f.name != "__td_ui_handler");
    }
  }
}

// D-75 H4：UI 恢复唤醒接线三态对照（设计 §9 的 5–6 项）。
// Activity（debug/正式版）含接线且全程出 DEX 并自验通过；
// NativeActivity 载体不含接线（反向断言，旧行为复现）；
// debug 版的帧回调（doFrame/onClick）与唤醒 run() 共存。
static void test_d75_ui_resume_carrier_wiring() {
  auto has_wiring = [](const CarrierClass& cls) {
    return std::find(cls.interfaces.begin(), cls.interfaces.end(),
                     "java/lang/Runnable") != cls.interfaces.end() &&
           find_method(cls, "run") != nullptr &&
           find_method(cls, "nativeOnUiResume") != nullptr &&
           std::any_of(cls.fields.begin(), cls.fields.end(),
                       [](const CarrierField& f) {
                         return f.name == "__td_ui_handler";
                       });
  };
  // (a) Activity + debug：接线在，且与 debug 标识三接口共存。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity,
                                    "webviewdemo", true);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      CHECK(has_wiring(*cls));
      CHECK(cls->interfaces.size() == 4);  // Runnable + 三 debug 接口
      CHECK(find_method(*cls, "onClick") != nullptr);
      CHECK(find_method(*cls, "doFrame") != nullptr);
      CHECK(find_method(*cls, "surfaceCreated") != nullptr);
    }
    DexBackend backend(ir, nullptr, diags);
    backend.set_package("com.example.demo");
    backend.set_carrier_kind(CarrierKind::kActivity);
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!diags.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "Activity debug 版 DEX（含 run()）须通过校验");
    }
  }
  // (b) Activity + 正式版：接线在，debug 标识不在。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity,
                                    "webviewdemo", false);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      CHECK(has_wiring(*cls));
      CHECK(cls->interfaces.size() == 1);  // 仅 Runnable
      CHECK(find_method(*cls, "onClick") == nullptr);
      CHECK(find_method(*cls, "doFrame") == nullptr);
    }
    DexBackend backend(ir, nullptr, diags);
    backend.set_package("com.example.demo");
    backend.set_carrier_kind(CarrierKind::kActivity);
    backend.set_so_name("demo");
    backend.set_debug_build(false);
    DexFile dex = backend.emit_dex();
    CHECK(!diags.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "Activity 正式版 DEX（含 run()）须通过校验");
    }
  }
  // (c) NativeActivity 载体：唤醒接线全无（负面对照——同一检查在
  // 无接线的载体上须报缺失，否则检查不敏感）；S4-DBG：debug 标识
  // 在场（三接口 + setupDebugSurface），不属接线。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      CHECK(!has_wiring(*cls));
      CHECK(cls->interfaces.size() == 3);  // 三 debug 接口，无 Runnable
      CHECK(find_method(*cls, "setupDebugSurface") != nullptr);
      CHECK(find_method(*cls, "surfaceCreated") != nullptr);
      CHECK(find_method(*cls, "run") == nullptr);
      CHECK(find_method(*cls, "nativeOnUiResume") == nullptr);
    }
    DexBackend backend(ir, nullptr, diags);
    backend.set_package("com.example.demo");
    backend.set_so_name("demo");
    DexFile dex = backend.emit_dex();
    CHECK(!diags.has_errors());
    CHECK(!dex.bytes.empty());
    if (!dex.bytes.empty()) {
      Diagnostics vdiags;
      CHECK_MSG(verify_dex_bytes(dex.bytes, vdiags),
                "NativeActivity 版 DEX（无接线）须通过校验");
    }
  }
}


// S4-DBG：负面对照——同一组新结构检查，debug 版 DEX 通过、正式版
// DEX 失败。旧 Dialog 版 DEX 已无法重建（构建器已删），故用正式版
// DEX（无缎带形态）作“旧形态”对照 + 新 DEX 无 Dialog 引用断言；
// 不得虚构 Dialog DEX。
static void test_debug_badge_surfaceview_negative_control() {
  // 正向：debug 版 DEX 通过新结构检查。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity,
                                    "webviewdemo", true);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      const CarrierMethod* setup = find_method(*cls, "setupDebugSurface");
      CHECK(setup != nullptr);
      if (setup != nullptr) {
        // 含 SurfaceView 创建与 setZOrderOnTop，无 Dialog 引用。
        bool has_sv = false, has_z = false;
        for (const DexRefFixup& f : setup->ref_fixups) {
          CHECK(f.class_desc != "Landroid/app/Dialog;");
          if (f.kind == DexRefFixup::Kind::Type &&
              f.value == "Landroid/view/SurfaceView;")
            has_sv = true;
          if (f.name == "setZOrderOnTop") has_z = true;
        }
        CHECK(has_sv);
        CHECK(has_z);
      }
      const CarrierMethod* click = find_method(*cls, "onClick");
      CHECK(click != nullptr);
      if (click != nullptr) {
        bool has_log = false;
        bool has_expanded = false;
        for (const DexRefFixup& f : click->ref_fixups) {
          CHECK(f.class_desc != "Landroid/app/Dialog;");
          if (f.name == "nativeOnDebugLog") has_log = true;
          if (f.name == "__td_dbg_expanded") has_expanded = true;
        }
        CHECK(has_log);       // S4-SF：onClick 拼诊断行走 nativeOnDebugLog
        CHECK(has_expanded);  // S4-SF：onClick 读写 DEX 字段 __td_dbg_expanded
      }
      const CarrierMethod* frame = find_method(*cls, "doFrame");
      CHECK(frame != nullptr);
      if (frame != nullptr) {
        bool has_draw = false;
        bool has_log = false;
        for (const DexRefFixup& f : frame->ref_fixups) {
          CHECK(f.name != "setText");
          if (f.name == "drawDebugPanel") has_draw = true;
          if (f.name == "nativeOnDebugLog") has_log = true;
        }
        CHECK(has_draw);  // S4-SF：doFrame 窗口结束且展开时画面板
        CHECK(has_log);   // S4-SF：doFrame 拼 fps 行走 nativeOnDebugLog
      }
    }
  }
  // 负向：正式版 DEX 跑同一检查失败（setupDebugSurface 缺失）。
  {
    Diagnostics diags;
    IrModule ir = make_ir({"申请权限完毕"});
    CarrierSet set = build_carriers(ir, ir.module_name, nullptr, diags,
                                    false, CarrierKind::kActivity,
                                    "webviewdemo", false);
    CHECK(!diags.has_errors());
    const CarrierClass* cls =
        find_class(set, "com/example/demo/TieDirectActivity");
    CHECK(cls != nullptr);
    if (cls != nullptr) {
      CHECK(find_method(*cls, "setupDebugSurface") == nullptr);
      CHECK(find_method(*cls, "onClick") == nullptr);
      CHECK(find_method(*cls, "doFrame") == nullptr);
      CHECK(find_method(*cls, "surfaceCreated") == nullptr);
      CHECK(find_method(*cls, "nativeOnDebugSetup") == nullptr);
      CHECK(find_method(*cls, "nativeOnDebugToggle") == nullptr);
    }
  }
}

int main() {
  test_no_events_no_carriers();
  test_permission_event_builds_activity();
  test_broadcast_event_builds_receiver();
  test_both_events_two_classes();
  test_static_receiver_flag_builds_receiver();  // 第 3 段 W9
  test_binding_ref_triggers();
  test_carrier_alloc_trigger();  // 第 3 段 W10：`new` 载体类触发
  test_empty_package_reports_td_d_101();
  test_template_code_units();
  test_jni_export_name();
  test_manifest_decl_overload();
  test_line_map_entries();
  test_synthetic_class_builds_carrier();
  test_synthetic_only_implies_activity();
  test_code_holder_only_implies_activity();  // 第 3 段 W11
  test_activity_fields_materialized_on_carrier();  // D-INT-56
  test_js_interface_only_implies_activity();  // 第 3 段 W11
  test_js_and_code_holder_implies_activity();  // 第 3 段 W11
  test_task_capture_td_d_107();  // 第 3 段 W11
  test_ptr_capture_td_d_107();  // 第 3 段 W11
  test_synthetic_class_conflict_binding_td_d_121();
  test_synthetic_class_conflict_skeleton_td_d_121();
  test_synthetic_init_super_args_td_d_109();
  // 第 3 段 W5：模板 5 类 + JS 接口类 + 平台校验。
  test_webview_client_trigger_and_shape();
  test_webchrome_client_trigger_and_shape();
  test_tts_listeners_trigger_and_shape();
  test_overlay_listener_trigger_and_shape();
  test_all_templates_together();
  test_template_forward_code_units();
  test_js_interface_class_shape();
  test_js_interface_init_code_units();
  test_js_interface_bad_return_type_td_d_116();
  test_js_interface_bad_param_type_td_d_116();
  test_platform_verification_all_present();
  test_platform_missing_method_bnd_134_skips_class();
  test_platform_signature_mismatch_td_d_117();
  test_platform_missing_super_td_d_111();
  test_platform_no_jar_skips_verification();
  test_activity_carrier_super_and_wrappers();  // D-INT-80
  test_dispatch_method_ins_registers();  // D-INT-81
  test_dispatch_probe_debug_only_dint115();  // D-INT-115 补：探针只在 debug 构建
  test_activity_carrier_user_oncreate_renamed();  // D-INT-80
  test_activity_carrier_wrappers_call_super_with_user_body();  // D-INT-82
  test_platform_verification_skips_td_renamed();  // D-INT-80
  test_native_carrier_oncreate_wrapper_cf1();  // S4-CF-N2 (a)
  test_native_carrier_oncreate_wrapper_no_user_body_cf1();  // S4-CF-N2 (a)
  test_native_carrier_start_destroy_not_renamed_cf1();  // S4-CF-N3
  test_native_carrier_td_super_call_stripped_cf1();  // S4-CF-N3
  test_take_surface_ref_native_only_cf1();  // S4-CF-N2 (a) 负面对照
  test_take_surface_ref_exact_dint111();  // D-INT-111：引用字符串钉死
  test_take_input_queue_ref_exact_cf4();  // S4-CF-N4 (b)：takeInputQueue 引用钉死 + dispatch 在原生载体上
  test_set_format_holder_ref_dint113();  // D-INT-113：setFormat 接收者须为 SurfaceHolder
  test_platform_verification_native_oncreate_cf1();  // CF-1 项 3
  test_activity_carrier_dex_verifies();  // D-INT-80
  test_activity_carrier_td_dex_verifies();  // D-INT-80
  test_activity_carrier_td_super_call_stripped();  // D-INT-80
  test_debug_badge_release_and_native();  // D-INT-95
  test_debug_badge_surfaceview_negative_control();  // S4-DBG
  test_d75_ui_resume_carrier_wiring();  // D-75 H4
  std::printf("carrier_templates: %d/%d passed\n", g_checks - g_failures,
              g_checks);
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
