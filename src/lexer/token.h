#pragma once

// Token 与 TokenKind（设计 §1.2.2）。
// 关键字 Token：kind 为 Keyword，canonical_kind 为注册表归一后
// 的具体种（如 KwClass）；非关键字 Token：canonical_kind == kind。
// 关键字具体种（KwPackage…KwImport）与设计 §2.1 的 KeywordKind
// 一一对应，为避免两套平行枚举，直接以 TokenKind 承载。

#include <cstdint>
#include <string>

#include "common/source_table.h"

namespace tiedirect {

enum class TokenKind : uint16_t {
  EndOfFile,
  Identifier,
  IntegerLiteral,
  LongLiteral,
  FloatLiteral,
  DoubleLiteral,
  StringLiteral,
  LongStringLiteral,
  CharLiteral,
  Keyword,
  // ---- 关键字具体种（须连续排列，is_keyword_kind 依赖此区间）----
  KwPackage,        // 包名
  KwClass,          // 类
  KwInherit,        // 继承（保留，第 1 阶段无产生式）
  KwVar,            // 变量
  KwConst,          // 常量
  KwWei,            // 为（保留）
  KwThis,           // 本对象
  KwSuper,          // 父对象
  KwBelongs,        // 属于
  KwCreate,         // 创建
  KwReturn,         // 返回
  KwEnd,            // 结束
  KwProperty,       // 属性（保留）
  KwEvent,          // 事件
  KwDefineEvent,    // 定义事件
  KwSubscribeEvent, // 订阅事件
  KwMethod,         // 方法
  KwPropRead,       // 属性读
  KwPropWrite,      // 属性写
  KwMatch,          // 假如
  KwCase,           // 是
  KwIf,             // 如果
  KwThen,           // 则
  KwElse,           // 否则
  KwAnd,            // 且（与 && 同义）
  KwOr,             // 或（与 || 同义）
  KwLoop,           // 循环
  KwBreak,          // 退出循环
  KwContinue,       // 跳过循环
  KwAwait,          // 等待
  KwTrue,           // 真
  KwFalse,          // 假
  KwEmpty,          // 空
  KwBoolType,       // 逻辑型
  KwImport,         // 导入
  KwFail,           // 失败（第 4 阶段 C2：失败 内置语句）
  KwUnion,          // 联合（第 4 阶段 Q_rsqrt：union 声明）
  // ---- 标点与运算符 ----
  At,         // @
  Hash,       // #
  Dollar,     // $（词法器只切分；普通位置出现由解析器报 TD-F-102，
              // 注解参数内 $属性名 为合法的属性引用）
  Dot,        // .
  Comma,      // ,
  Colon,      // :
  Semicolon,  // ;
  LParen,     // (
  RParen,     // )
  LBracket,   // [
  RBracket,   // ]
  LBrace,     // {
  RBrace,     // }
  Assign,     // =
  Equal,      // ==
  NotEqual,   // !=
  Less,       // <
  Greater,    // >
  LessEq,     // <=
  GreaterEq,  // >=
  ShiftLeft,  // <<（第 4 阶段 Q_rsqrt：移位 Token；`<<=` 仍分词为 < + <=，
              // 见 lexer.cpp；嵌套泛型闭合 `>>` 由解析器拆分，见 parser.cpp）
  ShiftRight, // >>（同上；`>>=` 仍分词为 > + >=）
  Plus,       // +
  Minus,      // -
  Star,       // *
  Slash,      // /
  Percent,    // %
  Caret,      // ^
  Amp,        // &
  Pipe,       // |
  Arrow,      // ->
  Swap,       // <=>
  Question,   // ?
  Ellipsis,   // ...
  Bang,       // !（一元 ! 不接受，解析器见之报 TD-F-201）
  Tilde,      // ~（一元按位非；@code Java 子集用，主语言不用）
};

struct Token {
  TokenKind kind = TokenKind::EndOfFile;
  std::string text;  // 原文（标识符/字面量取原文，含引号与后缀）
  TokenKind canonical_kind = TokenKind::EndOfFile;  // 关键字归一后的规范种
  SourceRange range;
};

inline bool is_keyword_kind(TokenKind kind) {
  return kind >= TokenKind::KwPackage && kind <= TokenKind::KwUnion;
}

// 供测试与 AST/Token 倾印使用的人类可读种名。
const char* token_kind_name(TokenKind kind);

}  // namespace tiedirect
