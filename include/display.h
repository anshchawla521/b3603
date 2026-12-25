/* Copyright (C) 2015 Baruch Even
 *
 * This file is part of the B3603 alternative firmware.
 *
 *  B3603 alternative firmware is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  B3603 alternative firmware is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with B3603 alternative firmware.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <stdint.h>

/* Glyph codes for display_show().
 *
 * display_show() takes characters, and converts them with
 * convert_char_to_displaycode(), which indexes display_number[] using
 * (ch - '0').  Indices 0..9 are the digits '0'..'9'; indices 10..17 are
 * extra glyphs that have no ASCII equivalent on a 7-segment display, so
 * they are passed as '0' + index.  These defines give them names.
 */
#define DISP_V    ((uint8_t)('0' + 10))
#define DISP_A    ((uint8_t)('0' + 11))
#define DISP_E    ((uint8_t)('0' + 12))
#define DISP_C    ((uint8_t)('0' + 13))
#define DISP_S    ((uint8_t)('0' + 14))
#define DISP_P    ((uint8_t)('0' + 15))
#define DISP_L    ((uint8_t)('0' + 16))
#define DISP_DASH ((uint8_t)('0' + 17))
#define DISP_BLANK ((uint8_t)' ')

void display_refresh(void);
void display_show(uint8_t ch1, uint8_t dot1, uint8_t ch2, uint8_t dot2, uint8_t ch3, uint8_t dot3, uint8_t ch4, uint8_t dot4);
