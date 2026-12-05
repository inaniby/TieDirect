// dex_try.h -- DEX try/catch records (stage-3 W2).
//
// Split out of carrier_templates.h (stage-3 W4) so the IR->Dalvik
// compiler (ir_to_dalvik.h) can use DexTryItem without including the
// whole carrier-template header (which itself includes ir_to_dalvik.h
// for DexRefFixup — a circular include otherwise).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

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

}  // namespace tiedirect
