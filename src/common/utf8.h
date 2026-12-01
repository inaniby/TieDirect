#pragma once

// UTF-8 解码/编码、码点列换算、全角标点归一化（设计 §2.1）。
// 归一化只覆盖三处：U+FF0C 全角逗号 ，、U+3001 顿号 、→ ','；
// U+FF1A 全角冒号 ：→ ':'。其余全角标点一律报错 TD-F-101，
// 不静默替换。归一化只发生在标点分词位置，标识符与字符串
// 字面量内部的全角标点不归一化。

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

namespace tiedirect {

// 严格 UTF-8 解码：拒绝超长编码、代理区码点与 > U+10FFFF。
// 成功时 cp 为码点，len 为字节数；失败返回 false。
bool decode_utf8(const std::string& s, size_t pos, char32_t& cp, size_t& len);
std::string encode_utf8(char32_t cp);
size_t count_codepoints(const std::string& s);
// 统计 line_text[0..byte_offset) 内的码点数（供列号换算）。
size_t codepoint_column(const std::string& line_text, size_t byte_offset);

// 全角标点归一化：只覆盖 ，/、/： 三处；其余返回 std::nullopt。
std::optional<char> normalize_fullwidth_punct(char32_t cp);
// 是否为“其余全角标点”（归一化表之外、须报 TD-F-101 的）。
bool is_fullwidth_punct(char32_t cp);
// 是否为全角字母/数字/下划线（标识符内出现报 TD-F-102）。
bool is_fullwidth_alnum(char32_t cp);

// CJK 标识符规则（设计 §2.1）：首字符 L* 或 '_'；后续字符
// L* / Nd / Mn / Mc / Pc / '$'（'$' 仅后续位置）；全角字符
// 一律不得进入标识符（is_ident_start/continue 对全角字符
// 一律返回 false，由调用方按 TD-F-102 处理）。
// 实现为 Unicode 通用类别的近似判定（未内嵌完整 UCD 表）：
// ASCII 字母与 '_'；CJK/希腊/西里尔/拉丁扩展等字母区按码点
// 范围判定；组合记号与十进制数字区按范围判定。
bool is_ident_start(char32_t cp);
bool is_ident_continue(char32_t cp);

}  // namespace tiedirect
