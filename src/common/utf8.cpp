#include "common/utf8.h"

namespace tiedirect {

bool decode_utf8(const std::string& s, size_t pos, char32_t& cp, size_t& len) {
  if (pos >= s.size()) return false;
  unsigned char c = static_cast<unsigned char>(s[pos]);
  if (c < 0x80) {
    cp = c;
    len = 1;
    return true;
  }
  int need = 0;
  char32_t val = 0;
  char32_t min = 0;
  if ((c & 0xE0) == 0xC0) {
    need = 1;
    val = c & 0x1F;
    min = 0x80;
  } else if ((c & 0xF0) == 0xE0) {
    need = 2;
    val = c & 0x0F;
    min = 0x800;
  } else if ((c & 0xF8) == 0xF0) {
    need = 3;
    val = c & 0x07;
    min = 0x10000;
  } else {
    return false;
  }
  if (pos + static_cast<size_t>(need) >= s.size()) return false;
  for (int i = 1; i <= need; ++i) {
    unsigned char cc = static_cast<unsigned char>(s[pos + static_cast<size_t>(i)]);
    if ((cc & 0xC0) != 0x80) return false;
    val = (val << 6) | (cc & 0x3F);
  }
  if (val < min) return false;              // 超长编码
  if (val > 0x10FFFF) return false;         // 超出 Unicode 范围
  if (val >= 0xD800 && val <= 0xDFFF) return false;  // 代理区
  cp = val;
  len = static_cast<size_t>(need) + 1;
  return true;
}

std::string encode_utf8(char32_t cp) {
  std::string out;
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
  return out;
}

size_t count_codepoints(const std::string& s) {
  size_t count = 0;
  size_t pos = 0;
  while (pos < s.size()) {
    char32_t cp = 0;
    size_t len = 0;
    if (!decode_utf8(s, pos, cp, len)) {
      ++pos;  // 非法字节按 1 列计，避免死循环
    } else {
      pos += len;
    }
    ++count;
  }
  return count;
}

size_t codepoint_column(const std::string& line_text, size_t byte_offset) {
  size_t count = 0;
  size_t pos = 0;
  size_t limit = byte_offset < line_text.size() ? byte_offset : line_text.size();
  while (pos < limit) {
    char32_t cp = 0;
    size_t len = 0;
    if (!decode_utf8(line_text, pos, cp, len)) {
      ++pos;
    } else {
      pos += len;
    }
    ++count;
  }
  return count;
}

std::optional<char> normalize_fullwidth_punct(char32_t cp) {
  switch (cp) {
    case 0xFF0C:  // 全角逗号 ，
    case 0x3001:  // 顿号 、
      return ',';
    case 0xFF1A:  // 全角冒号 ：
      return ':';
    default:
      return std::nullopt;
  }
}

bool is_fullwidth_punct(char32_t cp) {
  if (normalize_fullwidth_punct(cp).has_value()) return true;
  if (cp >= 0xFF01 && cp <= 0xFF0F) return true;  // ！＂＃＄％＆＇（）＊＋，－．／
  if (cp >= 0xFF1A && cp <= 0xFF20) return true;  // ：；＜＝＞？＠
  if (cp >= 0xFF3B && cp <= 0xFF40) return true;  // ［＼］＾＿｀
  if (cp >= 0xFF5B && cp <= 0xFF65) return true;  // ｛｜｝～｟｠｡｢｣､･
  if (cp >= 0x3000 && cp <= 0x303F) return true;  // CJK 符号与标点（含 。、〃）
  if (cp >= 0xFE30 && cp <= 0xFE4F) return true;  // CJK 兼容形
  if (cp == 0x2018 || cp == 0x2019 || cp == 0x201C || cp == 0x201D) return true;
  if (cp == 0x2014 || cp == 0x2026) return true;  // —— …
  return false;
}

bool is_fullwidth_alnum(char32_t cp) {
  if (cp >= 0xFF10 && cp <= 0xFF19) return true;  // 全角数字
  if (cp >= 0xFF21 && cp <= 0xFF3A) return true;  // 全角大写字母
  if (cp >= 0xFF41 && cp <= 0xFF5A) return true;  // 全角小写字母
  if (cp == 0xFF3F) return true;                  // 全角下划线
  return false;
}

namespace {

// 字母区（L* 近似）：拉丁、希腊、西里尔、亚美尼亚、希伯来、阿拉伯、
// 天城文、孟加拉、泰米尔、泰、老挝、藏、缅、格鲁吉亚、谚文、
// 平假名、片假名、注音、CJK 统一表意文字及扩展、兼容表意文字。
bool is_letter_range(char32_t cp) {
  if (cp >= 0x41 && cp <= 0x5A) return true;
  if (cp >= 0x61 && cp <= 0x7A) return true;
  if (cp == 0xAA || cp == 0xB5 || cp == 0xBA) return true;
  if (cp >= 0xC0 && cp <= 0xFF && cp != 0xD7 && cp != 0xF7) return true;
  if (cp >= 0x100 && cp <= 0x2FF) return true;
  if (cp >= 0x370 && cp <= 0x3FF) return true;
  if (cp >= 0x400 && cp <= 0x52F) return true;
  if (cp >= 0x531 && cp <= 0x58F) return true;
  if (cp >= 0x5D0 && cp <= 0x5EA) return true;
  if (cp >= 0x627 && cp <= 0x64A) return true;
  if (cp >= 0x900 && cp <= 0x97F) return true;
  if (cp >= 0x3041 && cp <= 0x3096) return true;  // 平假名
  if (cp >= 0x30A0 && cp <= 0x30FF) return true;  // 片假名
  if (cp >= 0x3105 && cp <= 0x312F) return true;  // 注音
  if (cp >= 0x3400 && cp <= 0x4DBF) return true;  // CJK 扩展 A
  if (cp >= 0x4E00 && cp <= 0x9FFF) return true;  // CJK 统一表意文字
  if (cp >= 0xAC00 && cp <= 0xD7A3) return true;  // 谚文音节
  if (cp >= 0xF900 && cp <= 0xFAFF) return true;  // CJK 兼容表意文字
  if (cp >= 0x20000 && cp <= 0x2A6DF) return true;  // CJK 扩展 B
  if (cp >= 0x2A700 && cp <= 0x2B73F) return true;  // CJK 扩展 C/D
  if (cp >= 0x2B740 && cp <= 0x2B81F) return true;  // CJK 扩展 D
  if (cp >= 0x2F800 && cp <= 0x2FA1F) return true;  // CJK 兼容补充
  return false;
}

// 组合记号（Mn/Mc 近似）与十进制数字（Nd，排除全角数字）。
bool is_mark_range(char32_t cp) {
  if (cp >= 0x300 && cp <= 0x36F) return true;
  if (cp >= 0x20D0 && cp <= 0x20FF) return true;
  if (cp >= 0xFE20 && cp <= 0xFE2F) return true;
  if (cp >= 0x1AB0 && cp <= 0x1AFF) return true;
  if (cp >= 0x1DC0 && cp <= 0x1DFF) return true;
  return false;
}

bool is_decimal_digit_range(char32_t cp) {
  if (cp >= 0x30 && cp <= 0x39) return true;
  if (cp >= 0x660 && cp <= 0x669) return true;
  if (cp >= 0x6F0 && cp <= 0x6F9) return true;
  if (cp >= 0x966 && cp <= 0x96F) return true;
  if (cp >= 0x9E6 && cp <= 0x9EF) return true;
  if (cp >= 0xA66 && cp <= 0xA6F) return true;
  if (cp >= 0xAE6 && cp <= 0xAEF) return true;
  if (cp >= 0xB66 && cp <= 0xB6F) return true;
  if (cp >= 0xBE6 && cp <= 0xBEF) return true;
  if (cp >= 0xC66 && cp <= 0xC6F) return true;
  if (cp >= 0xCE6 && cp <= 0xCEF) return true;
  if (cp >= 0xD66 && cp <= 0xD6F) return true;
  if (cp >= 0xE50 && cp <= 0xE59) return true;
  if (cp >= 0xED0 && cp <= 0xED9) return true;
  if (cp >= 0xF20 && cp <= 0xF29) return true;
  if (cp >= 0x1040 && cp <= 0x1049) return true;
  if (cp >= 0x17E0 && cp <= 0x17E9) return true;
  if (cp >= 0x1810 && cp <= 0x1819) return true;
  if (cp >= 0xFF10 && cp <= 0xFF19) return false;  // 全角数字：设计明文排除
  return false;
}

}  // namespace

bool is_ident_start(char32_t cp) {
  if (cp == '_') return true;
  if (cp < 0x80) {
    // ASCII 字母是标识符首字符。
    return (cp >= 'A' && cp <= 'Z') || (cp >= 'a' && cp <= 'z');
  }
  if (is_fullwidth_alnum(cp) || is_fullwidth_punct(cp)) return false;
  return is_letter_range(cp);
}

bool is_ident_continue(char32_t cp) {
  if (cp == '_' || cp == '$') return true;
  if (is_ident_start(cp)) return true;
  if (cp < 0x80) {
    // ASCII 数字是标识符后续字符。
    return cp >= '0' && cp <= '9';
  }
  if (is_fullwidth_alnum(cp) || is_fullwidth_punct(cp)) return false;
  if (is_decimal_digit_range(cp)) return true;
  if (is_mark_range(cp)) return true;
  return false;
}

}  // namespace tiedirect
