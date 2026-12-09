// 回调载体类模板（第 2 阶段，STAGE2-DESIGN.md §1.2.1 / §2.2）。
//
// 载体类模型：DEX 发射器的输入（不是 IR；应用类不进 DEX，F2=A）。
// 第 2 段固定 2 个类：TieDirectActivity（NativeActivity 子类，权限结果
// + Activity 结果转发）与 TieDirectReceiver（广播接收器）。
//
// build_carriers 从 IR 事件表 + binding_refs 现算需要哪些载体类
// （§2.1.2）：用到 #申请权限完毕 / #获得返回数据 / 请求权限类调用
// → TieDirectActivity；用到 #获得广播 / 注册广播接收器调用 →
// TieDirectReceiver。两者都不用时返回空 CarrierSet（问候程序仍无 DEX）。
//
// 包名来源：DexBackend 构造签名已冻结（无 ManifestDecl 参数），故主
// 入口取 IrModule.module_name（= 首文件包名，hir_builder 已填）；另
// 提供 ManifestDecl 重载供驱动接线时用（取 ManifestDecl.package_name）。
// 两路的触发判定相同；包名不一致时以调用方传入的为准。
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "backend-dex/dex_debug.h"
#include "backend-dex/dex_try.h"
#include "backend-dex/ir_to_dalvik.h"
#include "common/carrier_kind.h"  // D-INT-80：CarrierKind
#include "common/diagnostics.h"
#include "ir/ir.h"
#include "manifest/manifest_decl.h"

namespace tiedirect {

// 载体类模型：DEX 发射器的输入（不是 IR；应用类不进 DEX，F2=A）。
// try/catch 记录见 dex_try.h（第 3 段 W4 拆出，免循环引用）。

// 方法上的一个运行期注解（第 3 段 W5，设计 §4.1 E-1）：
// RuntimeVisibleAnnotations（annotations_directory_item +
// annotation_set_item + annotation_item + encoded_annotation）。
// 本阶段只发无元素的注解（如 @JavascriptInterface）；visibility
// 恒为 1（RUNTIME，Dalvik 规范值 0=BUILD、1=RUNTIME、2=SYSTEM）。
struct CarrierAnnotation {
  std::string type_desc;  // 如 "Landroid/webkit/JavascriptInterface;"
  uint8_t visibility = 1;
};

struct CarrierMethod {
  std::string name;            // 如 "onRequestPermissionsResult"
  std::string descriptor;      // 如 "(I[Ljava/lang/String;[I)V"
  uint32_t access_flags = 0;   // ACC_PUBLIC 等（DEX 值，总纲 §5.2）
  std::vector<uint16_t> code;  // 固定模板的方法体（16 位码元序列）
  // 方法体寄存器数（registers_size）与入参寄存器数（ins_size，
  // 含 this）；native 方法（code 为空）两者均为 0。
  uint16_t registers_size = 0;
  uint16_t ins_size = 0;
  uint16_t outs_size = 0;
  uint32_t debug_line = 0;     // 行号：对应 .t 事件声明行（§2.7）
  // 方法上的运行期注解（第 3 段 W5，E-1）。空表示无注解。
  std::vector<CarrierAnnotation> annotations;
  // 方法体先调 super 同名方法（第 3 段 W5）：只用于覆写平台虚方法
  // 且超类实现非空的模板方法（WebViewClient/WebChromeClient 的 void
  // 回调）；接口实现与 boolean 回调不调 super。build_ref_tables
  // 据此收集隐含的 super 方法引用（见 .cpp）。
  bool calls_super = false;
  // 固定形态转发方法（第 3 段 W5，设计 §4.2）：方法体 = iget-wide
  // mNativeHandle → [invoke-super] → invoke-static native →
  // [move-result] → return。非空时由 build 阶段的 fill 循环按
  // build_forward_method 生成 code；空表示手写体（第 2 段三方法）
  // 或编译器产物（ref_fixups）。
  std::string forward_native_name;
  std::string forward_native_descriptor;
  // 第 4 阶段 C13：任务事件通用转发（设计稿 §9.1）：此回调在既有
  // native 转发之外，另调本类的 nativeOnTaskEvent(handle, event_no,
  // arg)。非 0 时为 TD_EVENT_* 事件号（见 .cpp 的 kTaskEvent* 常量）；
  // 0 表示不转发（WebView/悬浮窗等非任务回调）。build_forward_method
  // 按此值在体末追加通用转发调用；arg 恒取 0（TTS 的登记句柄是话语
  // 编号字符串后缀，只由运行时解析，载体不解析——见 D-73）。
  int task_event_no = 0;
  // try 记录（第 3 段 W2）：按 start_addr 升序；范围可包含（嵌套）、
  // 不可部分重叠。空表示无异常处理（第 2 段形态）。
  std::vector<DexTryItem> tries;
  // IR→Dalvik 编译器（第 3 段 W4）产物：方法体内尚未回填的引用
  // （方法/字段/类型/字符串的表索引占位）与行号映射点。空表示该方法
  // 由模板手写（引用索引已内联），编译器产物则在 build_carriers 的
  // fill 阶段经 patch_compiled_refs 回填。
  std::vector<DexRefFixup> ref_fixups;
  // 行号映射点（地址，行号），按地址升序；空时沿用 debug_line 的
  // 单点形态（地址 0）。debug_info 发射器优先用此表。
  std::vector<std::pair<uint32_t, uint32_t>> debug_positions;
};

struct CarrierField {
  std::string name;            // 如 "mNativeHandle"
  std::string type;            // 描述符，如 "J"
  uint32_t access_flags = 0;   // ACC_PRIVATE 等
  // W8 资源 R 类字段常量初值：public static final int（或 int[]）。
  // has_constant_value 时发射 static_values（encoded_value）；数组型
  // 字段不写数组字面量（ART 不接受数组作静态初值，写 VALUE_NULL
  // 0x1e）；无常量初值的 static 字段按类型写零值（primitive 写零值、
  // 引用/数组型写 null 0x1e；D-INT-52 订正 D-INT-50 的 0x11）。
  bool has_constant_value = false;
  uint32_t constant_value = 0;              // 标量 int 初值
  std::vector<uint32_t> constant_array;     // int[] 初值（成员最终 ID）
};

struct CarrierClass {
  std::string binary_name;     // 如 "com/example/permissiondemo/TieDirectActivity"
  std::string super_name;      // 如 "android/app/NativeActivity"
  std::vector<std::string> interfaces;
  // 字段：mNativeHandle (J) 一个；其余字段第 2 段不加。
  std::vector<CarrierField> fields;
  std::vector<CarrierMethod> methods;  // direct + virtual，分组由发射器定
  // JS 接口类（第 3 段 W5，设计 §4.3）：方法为用户结绳方法（非平台
  // 覆写），平台签名校验只查父类存在，不查方法签名；<init> 为 (J)V。
  bool is_js_interface_class = false;
};

struct CarrierSet {
  std::vector<CarrierClass> classes;  // 第 2 段固定 2 个（§2.2）；
  // 第 3 段 W5 再加 5 个模板类（WebViewClient/WebChromeClient/TTS
  // 双监听器/悬浮窗监听器，设计 §4.2）与 JS 接口类（设计 §4.3）。
  uint32_t dex_version = 38;          // 038（已定，P2-1；039 须改此一处）
};

// 从 IR 现算载体类集合。package_name 为应用包名（点分，如
// "com.example.permissiondemo"）；为空且需要载体类时报 TD-D-101。
// binding_table 保留给第 3 段的父类核对（TD-D-111），第 2 段不消费，
// 可传 nullptr。
class BindingTable;  // 前置声明（见 dex_backend.h，D-BE-5）
// Stage 3 (W9, §7.3): static_receiver=true 时也生成 TieDirectReceiver
// —— @附加清单 声明了静态 receiver 的程序即使源码里从未订阅
// #获得广播/调 注册广播接收器()，清单指向的类也必须在 DEX 里存在，
// 否则 C5（MFT-341）会让构建失败。驱动层经 collect_static_receivers
// 算出该标志（manifest_gen.h）；直接调本函数时默认 false（只看 IR）。
// D-INT-80：carrier_kind 决定载体父类与 onCreate 形态（默认 native）；
// so_name 是 System.loadLibrary 要的 ASCII 名（Activity 模式下生成的
// onCreate 用 const-string 载入；驱动层由 deriveAsciiSoName 算出）。
// D-INT-95：debug_build 决定是否生成 debug 标识（Activity 载体的
// setupDebugSurface 合成方法 + onCreate 里的调用）。默认 true（与 Sema
// 的 debug_build_ 默认一致、与 CLI 默认 debug 构建一致）；正式版
// 构建（--release）传 false，DEX 里不含 "debug" 字符串。
CarrierSet build_carriers(const IrModule& ir, const std::string& package_name,
                          const BindingTable* bindings, Diagnostics& diags,
                          bool static_receiver = false,
                          CarrierKind carrier_kind = CarrierKind::kNative,
                          const std::string& so_name = "",
                          bool debug_build = true);
// D-INT-56: 活动类链。返回从最派生活动类起、沿 base_name 走到结绳
// 父类链的点式类名（最派生在前，不含 结绳.安卓.活动/活动 本身）；
// 无活动类时返回空。活动类 = base 链到达 结绳.安卓.活动（或 活动）
// 的类。DEX 后端用它物化活动字段（build_carriers）与改写字段引用
// （synth_classes 经 DexCodeContext 传进 ir_to_dalvik）。
std::vector<std::string> activity_chain_classes(const IrModule& ir);

// ManifestDecl 重载：包名取 decl.package_name，载体种类与 .so 名取
// decl.carrier_kind / decl.so_name（D-INT-80）。其余与上同。
// D-INT-95：debug_build 同上（默认 true；驱动层走 DexBackend，不经此重载）。
CarrierSet build_carriers(const IrModule& ir, const ManifestDecl& decl,
                          const BindingTable* bindings, Diagnostics& diags,
                          bool debug_build = true);

// W8 资源 R 类追加（定义见 carrier_templates.cpp，与 build_carriers
// 同文件——只链 carrier_templates 的二进制也须找得到它，见 D-INT-54）：
// 为每个已打包库生成 R 类（R$<类型> 内部类形态 + 外层 R 空类）。
// D-INT-54：必须在 build_ref_tables / patch_carrier_refs 之前调——载
// 体集须在排表前最终确定。R 类晚追加会改字段/字符串/类型表的排序，
// 已回填的引用索引随之失效：webview-demo 的 $code$0 曾把 #网页（活动
// 字段，WebView）读成 R$attr.title（int），另两处 const-string 也错
// 位（"bridge"→"VZ"、data: URL→"Z"）。build_carriers 内调用是唯一
// 正确位置（全部调用方都经此函数排表回填）。
void append_resource_carriers(CarrierSet* carriers,
                              const BindingTable* bindings);

// JNI 导出名：Java_<包>_<类>_<方法>（第 1 阶段 §4.6：'_' 转义为 "_1"，
// '.' 与 '/' 均转义为 '_'）。载体 native 方法名全是 ASCII，无中文转义。
std::string jni_export_name(const std::string& package_name,
                            const std::string& class_simple_name,
                            const std::string& method_name);

// 行号映射条目（设计 §2.7）：每个有代码的载体方法一条；<init> 与找不
// 到处理函数的事件方法记 source "template"。
std::vector<LineMapEntry> carrier_line_map(const IrModule& ir,
                                           const CarrierSet& carriers);

// ---- DEX 引用表排序与查找（发射器与载体模板共用的纯函数） ----
// 载体模板的方法体是 16 位码元序列，invoke/iget 的引用操作数必须是
// 最终的方法/字段表索引；而索引只有按 DEX 规范排好表才知道。本模块
// 在建码时用 build_ref_tables() 查索引，发射器用同一份表布局文件，
// 两边不可能错位。校验器（dex_verify.*）不使用本表：它从文件字节
// 独立重算排序与引用，表排错了会在校验层被抓住（D-INT-30 的教训：
// 检查与被检查对象不得共用同一张表——此处共用的是“排表”，而非
// opcode 表；opcode 表仍是三份独立的拼写，见各 .cpp 文件头）。
// 排序规则（总纲 §5.1）：字符串按 UTF-16 码元排序；类型按字符串索
// 引排序；proto 先按返回类型、再按参数表字典序；字段按（定义类、
// 字段名、类型）；方法按（定义类、方法名、proto）。
struct DexRefTables {
  struct MethodRef {
    std::string class_desc;  // 如 "Lcom/example/demo/TieDirectActivity;"
    std::string name;        // 如 "onRequestPermissionsResult"
    std::string proto;       // 描述符，如 "(I[Ljava/lang/String;[I)V"
  };
  struct FieldRef {
    std::string class_desc;
    std::string name;
    std::string type;        // 如 "J"
  };
  struct Proto {
    std::string shorty;                 // 如 "VILL"
    std::string return_type;            // 如 "V"
    std::vector<std::string> params;    // 如 ["I", "[Ljava/lang/String;", "[I"]
  };
  std::vector<std::string> strings;  // 已按 UTF-16 码元排序、去重
  std::vector<std::string> types;    // 类型描述符，已排序、去重
  std::vector<Proto> protos;         // 已排序、去重
  std::vector<MethodRef> methods;    // 已排序、去重
  std::vector<FieldRef> fields;      // 已排序、去重
  // ---- 第 3 段 W7：哈希索引（性能修复） ----
  // 旧实现是线性扫描：add_method 去重 65k²/2 次比较、string_index
  // 每次比较都算 UTF-16 键、排序比较器每次调线性查找；65,536 引用
  // 规模下单建表约 35 秒、完整发射超 10 分钟。现全部查找走惰性建
  // 立的哈希表（首次查找时由向量内容建表；向量此后不再变动，故索
  // 引永不失效）。排序结果与旧实现逐字节一致（同一比较谓词，只
  // 是查找变 O(1)；回归见 448 字节探针 + 全量套件）。
  mutable bool index_built_ = false;
  mutable std::unordered_map<std::string, int> string_index_;
  mutable std::unordered_map<std::string, int> type_index_;
  mutable std::unordered_map<std::string, int> proto_index_;
  mutable std::unordered_map<std::string, int> method_index_;
  mutable std::unordered_map<std::string, int> field_index_;
  mutable std::unordered_map<std::string, int> proto_desc_index_;
  void ensure_index() const;
  int string_index(const std::string& s) const;
  int type_index(const std::string& t) const;
  int proto_index(const std::string& return_type,
                  const std::vector<std::string>& params) const;
  // 按方法描述符 "(params)return" 查 proto 索引；描述符非法返回 -1。
  int proto_index_for_descriptor(const std::string& descriptor) const;
  int method_index(const std::string& class_desc, const std::string& name,
                   const std::string& proto) const;
  int field_index(const std::string& class_desc, const std::string& name,
                  const std::string& type) const;
};

// 从 CarrierSet 收集全部引用并排好表。除类自身的方法/字段外，还含
// 模板代码隐含的引用（由方法名推导，规则见 .cpp）：每个类的 <init>
// 隐含 super.<init>；onRequestPermissionsResult 隐含 super 同名方法；
// onActivityResult 隐含 android/app/Activity 同名方法（设计 §2.2.2）；
// onReceive 隐含 android/content/Intent.getAction。
// 描述符非法时返回空表并报 TD-D-105/107（调用方须先查 diags）。
DexRefTables build_ref_tables(const CarrierSet& carriers, Diagnostics& diags);

// 按给定表把 CarrierSet 里各方法的 ref_fixups 回填成引用索引
// （第 3 段 W4）。可重入：索引只按 fixup（类/名/proto）查表，不读
// 当前码元值。D-INT-63：multidex 分包后须按每 dex 的子表再调一次
// （全表索引在子 dex 里指错）。找不到引用报 TD-D-109。
bool patch_carrier_refs(CarrierSet& skeleton, const DexRefTables& tables,
                        Diagnostics& diags);

}  // namespace tiedirect
