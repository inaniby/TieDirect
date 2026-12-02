// DEX 文件布局发射（第 2 阶段，设计 §2.4 / §2.5）。
//
// 布局：header（112 字节，magic dex\n038\0）→ string_ids → type_ids →
// proto_ids → field_ids → method_ids → class_defs → data（string_data、
// type_list、class_data、code_item、debug_info_item）→ map_list。
// checksum = 除 magic 与本字段外其余内容的 Adler-32；signature = 除
// magic/checksum/本字段外其余内容的 20 字节 SHA-1（src/common/crypto）。
//
// 写盘前自验（TD-D-114）：各 id 表排序且无重复、class_defs 无同名重复、
// map_list 按偏移排序且不重叠、计数 ≤ 65535、描述符合法、每方法控制
// 流直线且有唯一出口（return-* opcode 与 proto 返回类型一致，
// D-INT-30）、move-result* 紧跟 invoke-kind、checksum 与 signature
// 与内容一致。自验不过即不写盘（返回空向量）。
#pragma once

#include <cstdint>
#include <vector>

#include "backend-dex/carrier_templates.h"
#include "backend-dex/dex_cache.h"
#include "backend-dex/multidex.h"
#include "common/diagnostics.h"

namespace tiedirect {

class BindingTable;  // 前置声明（见 dex_backend.h，D-BE-5）

struct DexEmitStats {
  uint32_t method_ref_count = 0;  // method_ids 条数
  uint32_t field_ref_count = 0;   // field_ids 条数
  uint32_t dex_bytes = 0;
  uint32_t dex_version = 38;
};

// 发射一个 DEX 文件的全部字节。bindings 保留给第 3 段的平台绑定引用
// 计数，第 2 段不消费，可传 nullptr。失败时报 TD-D-101/102/103/105/
// 106/107/108/112/114 并返回空向量；stats 非空时只在成功时填写。
std::vector<uint8_t> emit_dex_bytes(const CarrierSet& carriers,
                                    const BindingTable* bindings,
                                    Diagnostics& diags,
                                    DexEmitStats* stats = nullptr);

// 多 dex 发射（第 3 段 W7，设计 §5）。总引用 ≤ 65,536 时与
// emit_dex_bytes 等价（单 dex，TD-D-102/103 语义不变）；超限时
// 按 partition_carriers 分包后逐 dex 发射（--no-multidex 时仍报
// TD-D-102/103，不分包）。cache 为空即不用缓存；非空时每 dex 的
// 每类先查缓存（命中复用码元、miss 存入），损坏回退全量发射并记
// TD-D-116 警告。成功返回每 dex 的字节（[0] 为主 dex）；失败返
// 回空向量，诊断已记；stats 非空时与返回值一一对应。
std::vector<std::vector<uint8_t>> emit_dex_files(
    const CarrierSet& carriers, const BindingTable* bindings,
    const MultidexOptions& opts, DexCache* cache, Diagnostics& diags,
    std::vector<DexEmitStats>* stats = nullptr);

}  // namespace tiedirect
