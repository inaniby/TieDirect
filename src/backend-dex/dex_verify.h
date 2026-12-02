// DEX 独立校验（第 2 阶段，设计 §2.5，TD-D-115）。
//
// 与发射器零共用代码：自带 LEB128 / MUTF-8 解码、header 解析、反汇编
// 与 debug_info 状态机解码。核对：header / 各 id 表排序与去重 /
// proto shorty / class_defs 顺序与 class_data 四组列表升序 / map_list /
// checksum 与 SHA-1 / code_item 结构（return opcode 与 proto 返回类型
// 一致，D-INT-30）/ debug_info 可完整解码。任一项不过即报 TD-D-115
// （附校验项编号）并返回 false。
#pragma once

#include <cstdint>
#include <vector>

#include "common/diagnostics.h"

namespace tiedirect {

// 校验 DEX 字节。成功返回 true；失败时向 diags 报一条 TD-D-115
// （附校验项编号与详情）并返回 false。
bool verify_dex_bytes(const std::vector<uint8_t>& bytes, Diagnostics& diags);

}  // namespace tiedirect
