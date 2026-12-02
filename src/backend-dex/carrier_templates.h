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
#include <vector>

#include "backend-dex/dex_debug.h"
#include "common/diagnostics.h"
#include "ir/ir.h"
#include "manifest/manifest_decl.h"

namespace tiedirect {

// 载体类模型：DEX 发射器的输入（不是 IR；应用类不进 DEX，F2=A）。
// try-catch 的 DEX 形态（第 3 段 W2）：一条 try 记录覆盖一段指令，
// 处理块按源码顺序；type_desc 为空表示 catch-all（finally），只许
// 为每条 try 的最后一个处理块。
struct DexTryHandler {
  std::string type_desc;  // JVM 描述符，如 "Ljava/lang/IOException;"；"" = catch-all
  uint16_t handler_addr = 0;  // 处理块入口（码元地址，相对方法体首条指令）
};

struct DexTryItem {
  uint16_t start_addr = 0;   // try 覆盖的首条指令（码元地址）
  uint16_t insn_count = 0;   // 覆盖的指令数（码元数）
  std::vector<DexTryHandler> handlers;  // 捕获类型按源码顺序；catch-all 在末尾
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
  // try 记录（第 3 段 W2）：按 start_addr 升序；范围可包含（嵌套）、
  // 不可部分重叠。空表示无异常处理（第 2 段形态）。
  std::vector<DexTryItem> tries;
};

struct CarrierField {
  std::string name;            // 如 "mNativeHandle"
  std::string type;            // 描述符，如 "J"
  uint32_t access_flags = 0;   // ACC_PRIVATE 等
};

struct CarrierClass {
  std::string binary_name;     // 如 "com/example/permissiondemo/TieDirectActivity"
  std::string super_name;      // 如 "android/app/NativeActivity"
  std::vector<std::string> interfaces;
  // 字段：mNativeHandle (J) 一个；其余字段第 2 段不加。
  std::vector<CarrierField> fields;
  std::vector<CarrierMethod> methods;  // direct + virtual，分组由发射器定
};

struct CarrierSet {
  std::vector<CarrierClass> classes;  // 第 2 段固定 2 个（§2.2）
  uint32_t dex_version = 38;          // 038（已定，P2-1；039 须改此一处）
};

// 从 IR 现算载体类集合。package_name 为应用包名（点分，如
// "com.example.permissiondemo"）；为空且需要载体类时报 TD-D-101。
// binding_table 保留给第 3 段的父类核对（TD-D-111），第 2 段不消费，
// 可传 nullptr。
class BindingTable;  // 前置声明（见 dex_backend.h，D-BE-5）
CarrierSet build_carriers(const IrModule& ir, const std::string& package_name,
                          const BindingTable* bindings, Diagnostics& diags);
// ManifestDecl 重载：包名取 decl.package_name，其余与上同。
CarrierSet build_carriers(const IrModule& ir, const ManifestDecl& decl,
                          const BindingTable* bindings, Diagnostics& diags);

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

}  // namespace tiedirect
