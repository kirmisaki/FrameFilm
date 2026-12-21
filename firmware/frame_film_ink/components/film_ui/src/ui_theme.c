/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (c) 2026 kiritro
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 *
 * FileName : /film_ui/src/ui_theme.c
 * Author: Kiritro  Version: v0.1  Date: 2026/12/20
 * Description: 主题层：ColorFast 色板索引 → RGB（测试/预览用，与 convert.js 的 CF_PALETTE_FAST 一致）
 * ChangeLog: Change Notes
 *
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
#include "ui_theme.h"

/*********************************************************************
 * CONSTANTS
 */
/* CF_PALETTE_FAST（tools/ForFilm/js/convert.js），64 项，下标即 8bpp 索引 */
static const uint32_t m_palette_rgb[64] =
{
    0x000000, 0x000000, 0x000000, 0x1E192F, 0x3E2538, 0x6C3E48, 0x753C31, 0xAC613A,
    0x29294F, 0x3A3E5B, 0x454664, 0x4E4E66, 0x79727A, 0x96837F, 0xAB9178, 0xC6AA82,
    0x2D3870, 0x6E728B, 0xA3A4A9, 0xC5C5BB, 0x000000, 0xFFFFFF, 0xFFFFFF, 0xFFFFFF,
    0x222254, 0x252557, 0x26265C, 0x282760, 0x423F6E, 0x6B5675, 0x856C70, 0xB69284,
    0x153C87, 0x205490, 0x265A93, 0x2A5F95, 0x467C9E, 0x6993A3, 0x81A299, 0xADB898,
    0x3F181D, 0x5A181C, 0x5E171B, 0x61191D, 0x801E1F, 0x952523, 0x9D2D2B, 0xB44720,
    0x263753, 0x416565, 0x517569, 0x5E7F6A, 0x7B9570, 0x91A26E, 0xA9AA64, 0xC2BB60,
    0x3E3749, 0x91844D, 0xBBA746, 0xD3B93E, 0x000000, 0x000000, 0x000000, 0xDBC639,
};

/*********************************************************************
 * GLOBAL FUNCTIONS
 */

uint32_t ui_theme_rgb(uint8_t index)
{
    return m_palette_rgb[index & 0x3Fu];
}
