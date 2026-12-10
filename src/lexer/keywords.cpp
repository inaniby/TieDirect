#include "lexer/keywords.h"

namespace tiedirect {

namespace {

// keywords.def 由 TIE_KEYWORD 宏展开为静态只读表。
#define TIE_KEYWORD(spelling, kind, lang) \
  {spelling, TokenKind::kind, LanguageTag::lang},
const KeywordEntry kKeywordTable[] = {
#include "lexer/keywords.def"
};
#undef TIE_KEYWORD

constexpr size_t kKeywordTableSize = sizeof(kKeywordTable) / sizeof(kKeywordTable[0]);

}  // namespace

const KeywordEntry* keyword_table_data() { return kKeywordTable; }
size_t keyword_table_size() { return kKeywordTableSize; }

std::optional<TokenKind> lookup_keyword(std::string_view spelling, LanguageTag lang) {
  // 表只有 36 行，线性查表即可；不依赖排序。
  for (size_t i = 0; i < kKeywordTableSize; ++i) {
    if (kKeywordTable[i].language == lang && kKeywordTable[i].spelling == spelling) {
      return kKeywordTable[i].kind;
    }
  }
  return std::nullopt;
}

std::string_view keyword_spelling(TokenKind kind, LanguageTag lang) {
  for (size_t i = 0; i < kKeywordTableSize; ++i) {
    if (kKeywordTable[i].language == lang && kKeywordTable[i].kind == kind) {
      return kKeywordTable[i].spelling;
    }
  }
  return std::string_view();
}

const char* token_kind_name(TokenKind kind) {
  switch (kind) {
    case TokenKind::EndOfFile: return "EOF";
    case TokenKind::Identifier: return "Identifier";
    case TokenKind::IntegerLiteral: return "IntegerLiteral";
    case TokenKind::LongLiteral: return "LongLiteral";
    case TokenKind::FloatLiteral: return "FloatLiteral";
    case TokenKind::DoubleLiteral: return "DoubleLiteral";
    case TokenKind::StringLiteral: return "StringLiteral";
    case TokenKind::LongStringLiteral: return "LongStringLiteral";
    case TokenKind::CharLiteral: return "CharLiteral";
    case TokenKind::Keyword: return "Keyword";
    case TokenKind::KwPackage: return "KwPackage";
    case TokenKind::KwClass: return "KwClass";
    case TokenKind::KwInherit: return "KwInherit";
    case TokenKind::KwVar: return "KwVar";
    case TokenKind::KwConst: return "KwConst";
    case TokenKind::KwWei: return "KwWei";
    case TokenKind::KwThis: return "KwThis";
    case TokenKind::KwSuper: return "KwSuper";
    case TokenKind::KwBelongs: return "KwBelongs";
    case TokenKind::KwCreate: return "KwCreate";
    case TokenKind::KwReturn: return "KwReturn";
    case TokenKind::KwEnd: return "KwEnd";
    case TokenKind::KwProperty: return "KwProperty";
    case TokenKind::KwEvent: return "KwEvent";
    case TokenKind::KwDefineEvent: return "KwDefineEvent";
    case TokenKind::KwSubscribeEvent: return "KwSubscribeEvent";
    case TokenKind::KwMethod: return "KwMethod";
    case TokenKind::KwPropRead: return "KwPropRead";
    case TokenKind::KwPropWrite: return "KwPropWrite";
    case TokenKind::KwMatch: return "KwMatch";
    case TokenKind::KwCase: return "KwCase";
    case TokenKind::KwIf: return "KwIf";
    case TokenKind::KwThen: return "KwThen";
    case TokenKind::KwElse: return "KwElse";
    case TokenKind::KwAnd: return "KwAnd";
    case TokenKind::KwOr: return "KwOr";
    case TokenKind::KwLoop: return "KwLoop";
    case TokenKind::KwBreak: return "KwBreak";
    case TokenKind::KwContinue: return "KwContinue";
    case TokenKind::KwAwait: return "KwAwait";
    case TokenKind::KwTrue: return "KwTrue";
    case TokenKind::KwFalse: return "KwFalse";
    case TokenKind::KwEmpty: return "KwEmpty";
    case TokenKind::KwBoolType: return "KwBoolType";
    case TokenKind::KwImport: return "KwImport";
    case TokenKind::KwFail: return "KwFail";
    case TokenKind::KwUnion: return "KwUnion";
    case TokenKind::At: return "At";
    case TokenKind::Hash: return "Hash";
    case TokenKind::Dollar: return "Dollar";
    case TokenKind::Dot: return "Dot";
    case TokenKind::Comma: return "Comma";
    case TokenKind::Colon: return "Colon";
    case TokenKind::Semicolon: return "Semicolon";
    case TokenKind::LParen: return "LParen";
    case TokenKind::RParen: return "RParen";
    case TokenKind::LBracket: return "LBracket";
    case TokenKind::RBracket: return "RBracket";
    case TokenKind::LBrace: return "LBrace";
    case TokenKind::RBrace: return "RBrace";
    case TokenKind::Assign: return "Assign";
    case TokenKind::Equal: return "Equal";
    case TokenKind::NotEqual: return "NotEqual";
    case TokenKind::Less: return "Less";
    case TokenKind::Greater: return "Greater";
    case TokenKind::LessEq: return "LessEq";
    case TokenKind::GreaterEq: return "GreaterEq";
    case TokenKind::ShiftLeft: return "ShiftLeft";
    case TokenKind::ShiftRight: return "ShiftRight";
    case TokenKind::Plus: return "Plus";
    case TokenKind::Minus: return "Minus";
    case TokenKind::Star: return "Star";
    case TokenKind::Slash: return "Slash";
    case TokenKind::Percent: return "Percent";
    case TokenKind::Caret: return "Caret";
    case TokenKind::Amp: return "Amp";
    case TokenKind::Pipe: return "Pipe";
    case TokenKind::Arrow: return "Arrow";
    case TokenKind::Swap: return "Swap";
    case TokenKind::Question: return "Question";
    case TokenKind::Ellipsis: return "Ellipsis";
    case TokenKind::Bang: return "Bang";
    case TokenKind::Tilde: return "Tilde";
  }
  return "?";
}

}  // namespace tiedirect
