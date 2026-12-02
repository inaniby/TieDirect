// DEX 类级增量缓存（第 3 阶段 W7，设计 §5.5，S3-N17）。
//
// 缓存对象：单个类的已发射方法码元（CarrierMethod.code 的 16 位码元
// 序列，逐方法序列化）。与绑定表缓存（第 4 段）是两张表，不得混淆。
//
// 键 = 类内容哈希（类名 + 父类 + 接口 + 字段表 + 方法表，含方法体
// 码元与 ref_fixups）+ 编译器版本号（0.0.1-dev）+ dex 版本基线
// （038）+ 本次分包的引用表指纹（全部 method/field 引用排序后的
// 哈希）。表指纹必须进键：码元里的 invoke/iget 操作数是全局表索
// 引，表一变索引即变；只在表指纹相同时复用的码元才与本次发射的
// 字节一致。键不匹配即失效；版本号变化即失效（键含版本号）。
//
// 位置：<工程>/.tie/dex-cache/（不入库）。每类一个文件
// <key-hex>.bin；文件形态：magic "TDC1" + payload 的 SHA-256
// （64 位 hex）+ payload。读不出、magic 不符、哈希不符即缓存损坏：
// 回退全量发射并记警告 TD-D-116（设计附录 A：缓存损坏警告形态；
// 不报错、不静默用坏缓存）。
//
// 命中不改变分包结果（分包按引用图算，与缓存无关；缓存只复用码元，
// 不省分包计算）。命中率由调用方在 --verbose 里打印
// （`dex-cache: hit=<n>/total=<n>`）。
//
// 诚实说明（W7 报告）：本阶段的缓存复用的是 build_carriers 已物化
// 在内存里的方法码元——命中时把缓存的码元写回发射输入（与本次
// 算出的码元逐字节核对一致后才算命中），发射器仍按全局表布局整
// 个 dex，故字节输出与无缓存时逐字节一致；缓存省掉的是“方法码元
// 再次物化”的路径（本阶段载体码元多为模板/编译器产物，物化成本
// 本就不大），真正的“跳过整类发射”须等第 4 段增量编译重构发射
// 器后才有时间收益。本模块交付的是键、命中/失效/损坏回退与命中
// 率统计的完整形态，不是计时收益。
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "common/diagnostics.h"

namespace tiedirect {

struct DexCacheStats {
  uint32_t hits = 0;
  uint32_t total = 0;
};

class DexCache {
 public:
  // dir 为空即禁用（lookup 一律 miss，store 不写盘，stats 全 0）。
  explicit DexCache(std::string dir);

  bool enabled() const { return !dir_.empty(); }
  const DexCacheStats& stats() const { return stats_; }
  const std::string& dir() const { return dir_; }

  // 引用表指纹：对已排好序的 method/field 引用表全体做 SHA-256。
  static std::string tables_fingerprint(const DexRefTables& tables);

  // 类内容哈希（不含表指纹）：类名 + 父类 + 接口 + 字段表 + 方法表。
  static std::string class_content_hash(const CarrierClass& cls);

  // 缓存键（hex）：class_content_hash + 表指纹 + 编译器版本 + 038。
  std::string key_for_class(const CarrierClass& cls,
                            const std::string& tables_fingerprint) const;

  // 命中返回该类各方法的码元（与 cls.methods 一一对应，按原顺序）；
  // miss/损坏返回 nullopt（损坏时记 TD-D-116 警告，不报错）。
  // 命中时 payload 的方法签名须与 cls.methods 逐项一致，否则按 miss
  // 处理（存疑即重编）。
  std::optional<std::vector<std::vector<uint16_t>>> lookup(
      const CarrierClass& cls, const std::string& tables_fingerprint,
      Diagnostics& diags);

  // 存入该类当前的方法码元（静默失败：写盘失败不报错，见 §5.5）。
  void store(const CarrierClass& cls,
             const std::string& tables_fingerprint);

 private:
  std::string dir_;
  DexCacheStats stats_;
};

}  // namespace tiedirect
