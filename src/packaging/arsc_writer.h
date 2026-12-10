// 最小 resources.arsc writer（第 4 阶段图标修法 D-INT-121）。
//
// 序列化池中的 mipmap 条目，外加 1 个 string/app_name 条目
// （D-INT-128：id 0x7f020000、值即应用 label 文本；aapt2 与 Aster
// 的 arsc 都有该类型，我方此前缺失）：1 package / 每类型 1 个
// TypeSpec / 每条目每密度 1 个 Type chunk（aapt2 同款形态：1 个
// entry id × N 个 density config，不是 N 个 entry id——清单引用的
// 0x7f010000 只按 entry id 解析，多 entry id 无法做密度选择；
// 实测对照：aapt2 对 5 密度图标只出 1 个 resource 0x7f010000 挂
// 5 个 config，见 /tmp/aapt2-ref/ref.apk 的 `aapt2 dump resources`）。
// ID 与池同源（取 finals_ 的 final_id，不另算）；写完自读校验
// （entry 数 = 池 mipmap 行数 + string 行、ID 与 (density → 文件)
// 逐项相等），不符报 MFT-353。其它类型（drawable 等库资源）不在
// 本轮范围内，仍无 arsc 条目（与今天无 arsc 的状态一致，不回归）。
//
// 形态对照（aapt2 build-tools 34 的输出）：全局串池 UTF-8、类型串池
// UTF-16、键串池 UTF-8；TypeSpec flags 按条目定——有非零密度
// config 的条目 0x100（如 mipmap），只有默认 config 的条目 0x0
// （如 string；真 aapt2 2.19 实测，见 /tmp/aaptref-arsc）；config
// 64 字节、density 在 +14、sdkVersion 在 +24（本 writer 写 0：
// res/ 路径无 -v4 后缀）；package 的 lastPublicType/lastPublicKey/
// typeIdOffset 均写 0（aapt2 同款）；每 chunk 4 字节对齐；时间戳
// 与 ZIP 无关。
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace tiedirect {

class Diagnostics;
class ResourcePool;

// ARSC 中一个 (entry, config) 的解析结果（供自读校验与 V-S11 复用）。
struct ArscEntry {
  uint32_t id = 0;       // 完整资源 ID，如 0x7f010000
  std::string type;      // 如 "mipmap"
  std::string name;      // 如 "ic_launcher"
  uint16_t density = 0;  // config 的 density（0 = 默认）
  std::string file;      // 全局串池里的值，如 res/mipmap-mdpi/ic_launcher.png
  uint32_t spec_flags = 0;  // 该 entry 的 TypeSpec flags（aapt2 口径：
                            // 有非零密度 config 为 0x100，否则 0x0）
};

// 最小解析：读回 package 名与全部 (entry, config) 行；结构非法、
// 串池越界、值非 TYPE_STRING 时返回 false（file 为空的行仍返回，
// 由调用方按 file 是否与预期一致判定）。
bool ParseResourcesArsc(const std::vector<uint8_t>& bytes,
                        std::string* package_name,
                        std::vector<ArscEntry>* entries);

// AXML 串池一个串的 UTF-8 编码（aapt2 同款）：[UTF-16 长度][UTF-8
// 长度] + 字节 + NUL（长度 <128 时各 1 字节，否则 2 字节、高位置位）。
// 清单写器（axml.cpp）与本 writer 共用同一编码，不得另发明码。
std::vector<uint8_t> EncodeUtf8String(const std::string& s);

// 最小 writer：序列化池中的 mipmap 条目 + string/app_name 条目
// （app_label，空则不写 string 条目）。池无 mipmap 行、某条目无
// 文件、自读校验不符时记 MFT-353 并返回空（fail-closed）。
std::vector<uint8_t> BuildResourcesArsc(const std::string& package_name,
                                        const ResourcePool& pool,
                                        const std::string& app_label,
                                        Diagnostics& diags);

}  // namespace tiedirect
