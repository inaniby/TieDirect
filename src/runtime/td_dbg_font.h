// td_dbg_font.h -- 手绘最小 ASCII 位图字体（S4-DBG-5）。
//
// 8x8 基元，每字形 8 字节（每行 1 字节，bit7 为最左像素）。覆盖空
// 格、% / - . :、0-9、A-Z、a-z，共 68 个字形；表外字符返回空心方框
// 字形（集外画方框占位）。逐字形手绘，不抄、不引任何第三方字库表
// 或公共域位图表（用户立规矩：字体自研、不带许可）。
//
// 链接形态：链接器只编一个运行时 C 文件（src/packaging/linker.cpp
// 的 runtime_c_path），故 td_runtime.c 以 #include "td_dbg_font.c"
// 把本文件并入同一 TU；字形表本身仍在本文件，不塞进 td_runtime.c。
#ifndef TIEDIRECT_TD_DBG_FONT_H
#define TIEDIRECT_TD_DBG_FONT_H

#include <stdint.h>

#define TD_DBG_FONT_GLYPH_ROWS 8
#define TD_DBG_FONT_GLYPH_COLS 8

// 返回字符 c 的 8 行位图（每行 1 字节）；表外字符返回空心方框字
// 形，永不返回 NULL。
const uint8_t* td_dbg_glyph(unsigned char c);

#endif  // TIEDIRECT_TD_DBG_FONT_H
