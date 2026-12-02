// 载体模板单测：触发判定、类/方法/字段形态、模板方法体精确码元、
// debug_line 来源、JNI 导出名。
#include <cstdio>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"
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
static IrType class_type(const std::string& name) {
  IrType t;
  t.kind = IrTypeKind::Class;
  t.qualified_name = name;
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
  const CarrierMethod* on_create = find_method(*act, "onCreate");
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
  test_synthetic_class_builds_carrier();
  test_synthetic_only_implies_activity();
  test_synthetic_class_conflict_binding_td_d_121();
  test_synthetic_class_conflict_skeleton_td_d_121();
  test_synthetic_init_super_args_td_d_109();
  std::printf("carrier_templates: %d/%d passed\n", g_checks - g_failures,
              g_checks);
  std::printf("TOTAL: %d passed, %d failed, 0 skipped\n",
              g_checks - g_failures, g_failures);
  return g_failures == 0 ? 0 : 1;
}
