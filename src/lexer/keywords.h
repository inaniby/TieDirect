#pragma once

// 关键字注册表：拼写查规范种（构建期宏展开为静态只读表），
// 也驱动补全与诊断（种 → 拼写列表，由注册表反向导出）。
// 设计 §2.1 的 KeywordKind 与 TokenKind 的关键字种一一对应，
// 为避免两套平行枚举，本注册表直接以 TokenKind 承载规范种。
// 一表两用、编译期静态表、拼写列唯一、中文关键字无大小写折叠。

#include <cstddef>
#include <optional>
#include <string_view>

#include "lexer/token.h"

namespace tiedirect {

enum class LanguageTag : uint8_t { Zh, En };

struct KeywordEntry {
  std::string_view spelling;  // 源码拼写（UTF-8）
  TokenKind kind;             // 规范种
  LanguageTag language;       // Zh（一期只有 Zh 行；En 行后加）
};

// 编译期生成的静态表；运行时只读。
const KeywordEntry* keyword_table_data();
size_t keyword_table_size();

// 查不到即普通标识符。lang 一期只传 Zh。
std::optional<TokenKind> lookup_keyword(std::string_view spelling,
                                        LanguageTag lang = LanguageTag::Zh);
// 反向导出：规范种 → 该语言的拼写；查不到返回空串。
std::string_view keyword_spelling(TokenKind kind, LanguageTag lang = LanguageTag::Zh);

}  // namespace tiedirect
