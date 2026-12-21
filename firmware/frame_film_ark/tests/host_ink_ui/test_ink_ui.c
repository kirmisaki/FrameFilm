/* Host-side sanity checks for frame_film_ark's Ink pure-C UI modules:
 *   ui_theme   palette table
 *   ui_draw8   8bpp primitives
 *   ui_ink_text baked 1bpp text
 *   ui_bg      menu / sleep / boot background generators
 *   ui_boot_bear  boot page mascot RLE blit (baked into boot background)
 *   hal_epd_mono_base  mono delta baseline encoding (rebase SAME / INVERT)
 *
 * No ESP-IDF / LVGL dependencies: compiled directly with the host C compiler.
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal_epd_mono_base.h"
#include "ui_bg.h"
#include "ui_boot_bear.h"
#include "ui_draw8.h"
#include "ui_ink_text.h"
#include "ui_theme.h"

static uint8_t g_frame[UI_THEME_BYTES];

static uint8_t at(const uint8_t *frame, int x, int y)
{
    assert(x >= 0 && x < UI_THEME_W && y >= 0 && y < UI_THEME_H);
    return frame[(size_t)y * UI_THEME_W + (size_t)x];
}

/* ---- palette ---- */
static void test_palette(void)
{
    assert(ui_theme_rgb(UI_COL_INK) == 0x000000);
    assert(ui_theme_rgb(UI_COL_PAPER) == 0xFFFFFF);
    assert(ui_theme_rgb(UI_COL_CARD) == 0xDBC639);
    assert(ui_theme_rgb(UI_COL_BOARD) == 0xC5C5BB);
    assert(ui_theme_rgb(UI_COL_ROSE) == 0xB69284);
    assert(ui_theme_rgb(UI_COL_SAGE) == 0xADB898);
    assert(ui_theme_rgb(UI_COL_NIGHT) == 0x6B5675);
    assert(ui_theme_rgb(UI_COL_RED) == 0x9D2D2B);
    assert(ui_theme_rgb(UI_COL_GOLD) == 0xD3B93E);
    assert(ui_theme_rgb(UI_COL_SAND) == 0xC6AA82);
    assert(ui_theme_rgb(UI_COL_BRICK) == 0xB44720);
    assert(ui_theme_rgb(UI_COL_TEAL) == 0x517569);
    assert(ui_theme_rgb(UI_COL_GRASS) == 0x7B9570);
    /* index is masked to 6 bits */
    assert(ui_theme_rgb((uint8_t)(UI_COL_CARD + 64)) == ui_theme_rgb(UI_COL_CARD));
}

/* ---- mono baseline encoding (hal_epd_mono_base.h) ---- */
static void test_mono_base(void)
{
    /* reverse bits: 0x80 -> 0x01, 0x01 -> 0x80, 0x0F -> 0xF0 */
    assert(hal_epd_mono_reverse_bits(0x80) == 0x01);
    assert(hal_epd_mono_reverse_bits(0x01) == 0x80);
    assert(hal_epd_mono_reverse_bits(0x0F) == 0xF0);
    assert(hal_epd_mono_reverse_bits(0x00) == 0x00);
    assert(hal_epd_mono_reverse_bits(0xFF) == 0xFF);

    /* code byte = reverse then invert (HAL_EPD_MONO_CODE_BIT_WHITE == 1) */
    assert(HAL_EPD_MONO_CODE_BIT_WHITE == 1);
    assert(HAL_EPD_MONO_INIT_CODE_BYTE == 0x00);
    assert(hal_epd_mono_code_byte(0xFF) == 0x00);
    assert(hal_epd_mono_code_byte(0x00) == 0xFF);
    assert(hal_epd_mono_code_byte(0x80) == 0xFE);
    assert(hal_epd_mono_code_byte(0x01) == 0x7F);

    /* SAME: baseline = code(bitmap); INVERT: baseline = ~code(bitmap) */
    const uint8_t bmp[4] = {0x00, 0xFF, 0x5A, 0x80};
    uint8_t same[4], inv[4];
    hal_epd_mono_base_fill(same, bmp, sizeof(bmp), 0);
    hal_epd_mono_base_fill(inv, bmp, sizeof(bmp), 1);
    for (size_t i = 0; i < sizeof(bmp); i++)
    {
        uint8_t c = hal_epd_mono_code_byte(bmp[i]);
        assert(same[i] == c);
        assert(inv[i] == (uint8_t)~c);
    }
    /* code(~b) == ~code(b): inverting the bitmap swaps SAME / INVERT baselines */
    uint8_t nb[4], inv2[4];
    for (size_t i = 0; i < sizeof(bmp); i++)
    {
        nb[i] = (uint8_t)~bmp[i];
    }
    hal_epd_mono_base_fill(inv2, nb, sizeof(nb), 0);
    assert(memcmp(inv, inv2, sizeof(inv)) == 0);
}

/* ---- draw8 primitives ---- */
static void test_draw8(void)
{
    static uint8_t buf[64 * 64];

    ui_canvas_t c = {buf, 64, 64};
    ui_draw8_clear(&c, 3);
    assert(at(buf, 0, 0) == 3 && at(buf, 63, 63) == 3);

    ui_draw8_rect(&c, 10, 12, 20, 8, 7);
    assert(at(buf, 10, 12) == 7 && at(buf, 29, 19) == 7);
    assert(at(buf, 30, 19) == 3 && at(buf, 9, 12) == 3);
    /* clipped draw does not corrupt out-of-range */
    ui_draw8_rect(&c, 60, 60, 20, 20, 9);
    assert(at(buf, 63, 63) == 9);

    ui_draw8_circle(&c, 32, 32, 10, 11);
    assert(at(buf, 32, 32) == 11 && at(buf, 32, 42) == 11 && at(buf, 22, 32) == 11);
    assert(at(buf, 32, 43) != 11 && at(buf, 21, 32) != 11);

    ui_draw8_circle_ring(&c, 32, 32, 20, 4, 13);
    /* ring covers r in (16, 20]: centre stays untouched */
    assert(at(buf, 32, 32) == 11);
    assert(at(buf, 32, 51) == 13);
    assert(at(buf, 32, 48) == 11);   /* r = 16 -> inside hole */
    assert(at(buf, 32, 53) != 13);

    ui_draw8_line(&c, 4, 4, 4, 40, 6, 15);
    assert(at(buf, 4, 20) == 15 && at(buf, 7, 20) == 15 && at(buf, 8, 20) != 15);

    ui_draw8_round_rect(&c, 0, 0, 32, 32, 10, 21);
    assert(at(buf, 16, 16) == 21 && at(buf, 1, 1) == 3);
    assert(at(buf, 16, 1) == 21 && at(buf, 10, 10) == 21);

    ui_draw8_round_rect_ring(&c, 0, 0, 32, 32, 10, 3, 23);
    assert(at(buf, 16, 16) == 21);   /* interior keeps fill */
    assert(at(buf, 16, 1) == 23);    /* top edge ring */
    assert(at(buf, 16, 2) == 23);
    assert(at(buf, 16, 3) == 21);

    /* rotated rect: centre + axis extremes */
    ui_draw8_clear(&c, 0);
    ui_draw8_round_rect_rot(&c, 32, 32, 40, 16, 4, 0.0, 31);
    assert(at(buf, 32, 32) == 31 && at(buf, 32, 24) == 31 && at(buf, 32, 40) == 31);
    assert(at(buf, 12, 32) == 31 && at(buf, 52, 32) == 31);
    assert(at(buf, 32, 20) != 31);
    ui_draw8_clear(&c, 0);
    ui_draw8_round_rect_rot(&c, 32, 32, 40, 16, 4, 90.0, 31);
    assert(at(buf, 32, 12) == 31 && at(buf, 32, 52) == 31);
    assert(at(buf, 12, 32) != 31);

    ui_draw8_round_rect_rot_ring(&c, 32, 32, 40, 16, 4, 0.0, 3, 33);
    assert(at(buf, 32, 32) == 0);    /* interior untouched by ring */
    assert(at(buf, 32, 52) == 33);   /* top edge of ring */

    /* polygon: axis-aligned square */
    ui_draw8_clear(&c, 0);
    const int sq[] = {10, 10, 30, 10, 30, 30, 10, 30};
    ui_draw8_polygon(&c, sq, 4, 44);
    assert(at(buf, 20, 20) == 44 && at(buf, 11, 11) == 44 && at(buf, 29, 29) == 44);
    assert(at(buf, 5, 20) != 44 && at(buf, 35, 20) != 44);

    /* degenerate inputs are ignored */
    ui_draw8_circle(&c, 0, 0, -1, 1);
    ui_draw8_rect(NULL, 0, 0, 1, 1, 1);
    ui_draw8_polygon(&c, sq, 2, 1);
}

/* ---- baked text ---- */
static void test_ink_text(void)
{
    assert(ui_ink_text_width(&ui_ink_f_wanan, "晚安") > 100);
    assert(ui_ink_text_width(&ui_ink_f_date, "12.20 SAT") > 40);
    assert(ui_ink_text_width(&ui_ink_f_dazuo, "打烊") > 30);

    static uint8_t buf[200 * 100];
    ui_canvas_t c = {buf, 200, 100};
    ui_draw8_clear(&c, 29);
    ui_ink_text_draw(&c, &ui_ink_f_wanan, "晚安", 30, 70, 0, 21);
    int count = 0;
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 200; x++)
            count += (buf[y * 200 + x] == 21);
    assert(count > 400);

    /* rotated draw still produces visible ink inside the canvas */
    ui_draw8_clear(&c, 63);
    ui_ink_text_draw_rot(&c, &ui_ink_f_dazuo, "打烊", 100, 60, 1, 100, 60, -7.0, 0);
    count = 0;
    for (int y = 0; y < 100; y++)
        for (int x = 0; x < 200; x++)
            count += (buf[y * 200 + x] == 0);
    assert(count > 100);
}

/* ---- menu background ---- */
static void test_bg_menu(void)
{
    memset(g_frame, 0xEE, sizeof(g_frame));
    ui_bg_menu(g_frame);

    /* board base and decorations */
    assert(at(g_frame, 0, 0) == UI_COL_BOARD);
    assert(at(g_frame, 28, 30) == UI_COL_ROSE);
    assert(at(g_frame, 456, 34) == UI_COL_SAGE);
    assert(at(g_frame, 22, 700) == UI_COL_ROSE);
    assert(at(g_frame, 444, 708) == UI_COL_GOLD);
    /* (mid-page decorations sit under the sleeve/card, as in the prototype) */
    assert(at(g_frame, 24, 262) == UI_COL_CARD);

    /* lanyard (rose, round caps extending above y=0) */
    assert(at(g_frame, 200, 26) == UI_COL_ROSE);
    assert(at(g_frame, 280, 26) == UI_COL_ROSE);

    /* sleeve / buckle / hole / card */
    assert(at(g_frame, 8, 300) == UI_COL_BOARD);
    assert(at(g_frame, 18, 300) == UI_COL_PAPER);
    assert(at(g_frame, 250, 360) == UI_COL_CARD);
    assert(at(g_frame, 200, 50) == UI_COL_BOARD);  /* buckle body */
    assert(at(g_frame, 216, 62) == UI_COL_PAPER);  /* buckle hole */
    assert(at(g_frame, 240, 300) == UI_COL_CARD);
    assert(at(g_frame, 30, 350) == UI_COL_CARD);
    assert(at(g_frame, 440, 640) == UI_COL_CARD);
    /* rounded corner of card falls back to sleeve white */
    assert(at(g_frame, 26, 78) == UI_COL_PAPER);

    /* only pure palette solids, no ink / night / dithering */
    for (size_t i = 0; i < sizeof(g_frame); i++)
    {
        uint8_t v = g_frame[i];
        assert(v == UI_COL_BOARD || v == UI_COL_PAPER || v == UI_COL_ROSE
               || v == UI_COL_SAGE || v == UI_COL_CARD || v == UI_COL_GOLD);
    }

    /* solid regions stay flat (no dithering): interior of card is 100% CARD */
    for (int y = 260; y < 340; y++)
        for (int x = 140; x < 340; x++)
            assert(at(g_frame, x, y) == UI_COL_CARD);
}

/* ---- sleep background ---- */
static void rotate_pt(double cx, double cy, double deg, double x, double y,
                      double *ox, double *oy)
{
    double rad = deg * 3.14159265358979323846 / 180.0;
    double cs = cos(rad), sn = sin(rad);
    double u = x - cx, v = y - cy;
    *ox = cx + u * cs - v * sn;
    *oy = cy + u * sn + v * cs;
}

static void test_bg_sleep(void)
{
    memset(g_frame, 0xEE, sizeof(g_frame));
    ui_bg_sleep(g_frame, 12, 20, UI_BG_WD_SAT, 0);

    /* night purple base; star; moon crescent */
    assert(at(g_frame, 0, 0) == UI_COL_NIGHT);
    assert(at(g_frame, 58, 70) == UI_COL_PAPER);
    assert(at(g_frame, 330, 80) == UI_COL_PAPER);   /* moon lit part */
    assert(at(g_frame, 396, 92) == UI_COL_NIGHT);   /* carved inner circle */
    assert(at(g_frame, 325, 100) == UI_COL_PAPER);
    assert(at(g_frame, 368, 54) == UI_COL_NIGHT);   /* inside carved circle */

    /* rose lanyard */
    assert(at(g_frame, 214, 73) == UI_COL_ROSE);
    assert(at(g_frame, 266, 73) == UI_COL_ROSE);

    /* rotated yellow card: centre of card (240,362) rotates about (240,170) by -7 deg */
    double x, y;
    rotate_pt(240, 170, -7.0, 240, 362, &x, &y);
    assert(at(g_frame, (int)floor(x + 0.5), (int)floor(y + 0.5)) == UI_COL_CARD);
    /* card rotated -7 keeps its fill everywhere around its local centre */
    const int probe_dx[4] = { -120, -110, 110, 120 };
    const int probe_dy[3] = { -40, 0, 40 };
    for (int iy = 0; iy < 3; iy++)
        for (int ix = 0; ix < 4; ix++)
        {
            rotate_pt(240, 170, -7.0, 240 + probe_dx[ix], 362 + probe_dy[iy], &x, &y);
            assert(at(g_frame, (int)floor(x + 0.5), (int)floor(y + 0.5)) == UI_COL_CARD);
        }

    /* red stamp rings (local centre 330,474; radius 46, thickness 4) */
    const double rr[2] = { 44.0, 36.0 };
    for (int k = 0; k < 2; k++)
    {
        for (int ang = 0; ang < 360; ang += 45)
        {
            double lx = 330.0 + rr[k] * cos(ang * 3.14159265358979323846 / 180.0);
            double ly = 474.0 + rr[k] * sin(ang * 3.14159265358979323846 / 180.0);
            rotate_pt(240, 170, -7.0, lx, ly, &x, &y);
            assert(at(g_frame, (int)floor(x + 0.5), (int)floor(y + 0.5)) == UI_COL_RED);
        }
    }

    /* card outline ink exists near the rotated top edge; count ink + white text */
    int ink = 0, white_wanan = 0, white_date = 0;
    for (int yy = 0; yy < UI_THEME_H; yy++)
        for (int xx = 0; xx < UI_THEME_W; xx++)
        {
            uint8_t v = at(g_frame, xx, yy);
            if (v == UI_COL_INK)
            {
                ink++;
            }
            if (v == UI_COL_PAPER && yy >= 590 && yy < 690 && xx >= 30 && xx < 220)
            {
                white_wanan++;
            }
            if (v == UI_COL_PAPER && yy >= 630 && yy < 675 && xx >= 300 && xx < 445)
            {
                white_date++;
            }
        }
    assert(ink > 1000);            /* card outline + eyes + zzz + 打烊 + smile */
    assert(white_wanan > 300);     /* 晚安 */
    assert(white_date > 100);      /* 12.20 周六 */

    /* English format differs (different glyph count region), still renders */
    static uint8_t g_en[UI_THEME_BYTES];
    ui_bg_sleep(g_en, 12, 20, UI_BG_WD_SAT, 1);
    int white_en = 0;
    for (int yy = 630; yy < 675; yy++)
        for (int xx = 300; xx < 445; xx++)
            white_en += (g_en[(size_t)yy * UI_THEME_W + (size_t)xx] == UI_COL_PAPER);
    assert(white_en > 100);
    /* upper part (stars / moon / lanyard / card top) is identical in both languages */
    assert(memcmp(g_en, g_frame, 580 * UI_THEME_W) == 0);
    assert(memcmp(g_en, g_frame, sizeof(g_frame)) != 0);

    /* out-of-range inputs are clamped, never crash */
    ui_bg_sleep(g_frame, 0, 0, 9, 0);
    assert(at(g_frame, 0, 0) == UI_COL_NIGHT);
}

/* ---- boot background ---- */
static void test_bg_boot(void)
{
    memset(g_frame, 0xEE, sizeof(g_frame));
    ui_bg_boot(g_frame);

    /* sage base (distinct from menu board / sleep night) + corner decorations */
    assert(at(g_frame, 0, 0) == UI_COL_SAGE);
    assert(at(g_frame, 8, 300) == UI_COL_SAGE);
    assert(at(g_frame, 28, 30) == UI_COL_ROSE);
    assert(at(g_frame, 456, 34) == UI_COL_PAPER);
    assert(at(g_frame, 22, 700) == UI_COL_PAPER);
    assert(at(g_frame, 444, 708) == UI_COL_GOLD);

    /* rose lanyard */
    assert(at(g_frame, 200, 26) == UI_COL_ROSE);
    assert(at(g_frame, 280, 26) == UI_COL_ROSE);

    /* sleeve: white with baked-in 3px ink outline */
    assert(at(g_frame, 18, 300) == UI_COL_PAPER);
    assert(at(g_frame, 14, 300) == UI_COL_INK);
    assert(at(g_frame, 465, 300) == UI_COL_INK);

    /* buckle + white hole (with ink rings) */
    assert(at(g_frame, 205, 52) == UI_COL_BOARD);
    assert(at(g_frame, 216, 62) == UI_COL_PAPER);
    assert(at(g_frame, 216, 47) == UI_COL_INK);

    /* yellow card (mono live area) with baked ink outline */
    assert(at(g_frame, 30, 350) == UI_COL_CARD);
    assert(at(g_frame, 240, 300) == UI_COL_CARD);
    assert(at(g_frame, 440, 640) == UI_COL_CARD);
    /* rounded corner of card falls back to sleeve white (outside card corner, inside sleeve) */
    assert(at(g_frame, 20, 120) == UI_COL_PAPER);
    assert(at(g_frame, 25, 300) == UI_COL_INK);     /* left card outline */

    /* kicker mascot (120x120): baked into the card at x=180..299, y=238..357 */
    assert(at(g_frame, 180 + 3, 238 + 3) == UI_COL_CARD);       /* transparent corner -> card */
    assert(at(g_frame, 180 + 48, 238 + 56) == UI_COL_BOARD);    /* head fill (palette 19) */
    assert(at(g_frame, 180 + 21, 238 + 41) == UI_COL_PAPER);    /* inner ear (palette 21) */
    assert(at(g_frame, 180 + 54, 238 + 69) == 12);              /* nose (palette 12 #79727A) */
    assert(at(g_frame, 180 + 79, 238 + 62) == UI_COL_INK);      /* eye */
    assert(at(g_frame, 179, 238) == UI_COL_CARD);               /* outside the tile untouched */
    assert(at(g_frame, 300, 238) == UI_COL_CARD);

    /* pure solids only (no dithering / no foreign colors) */
    for (size_t i = 0; i < sizeof(g_frame); i++)
    {
        uint8_t v = g_frame[i];
        assert(v == UI_COL_SAGE || v == UI_COL_PAPER || v == UI_COL_ROSE || v == UI_COL_GOLD
               || v == UI_COL_BOARD || v == UI_COL_CARD || v == UI_COL_INK || v == 12);
    }
    /* card interior is flat except the baked mascot tile; all dynamic boot UI goes there as I1 ink */
    for (int y = 150; y < 560; y++)
        for (int x = 50; x < 430; x++)
        {
            if (x >= 180 && x < 300 && y >= 238 && y < 358)
                continue;
            assert(at(g_frame, x, y) == UI_COL_CARD);
        }
}

/* ---- logical bg + I1 ink -> native 720x480 8bpp ---- */
static uint8_t g_i1[UI_THEME_W * UI_THEME_H / 8];
static uint8_t g_bg[UI_THEME_BYTES];
static uint8_t g_native[720 * 480];

static void i1_set_black(int x, int y)
{
    uint32_t idx = (uint32_t)y * UI_THEME_W + (uint32_t)x;
    g_i1[idx >> 3] &= (uint8_t)~(0x80u >> (idx & 7u));
}

static void test_compose_native(void)
{
    /* all white I1 -> native frame is just the logical background, rotated per mono mapping */
    memset(g_i1, 0xFF, sizeof(g_i1));
    memset(g_bg, UI_COL_CARD, sizeof(g_bg));
    memset(g_native, 0xEE, sizeof(g_native));

    /* logical (sx, sy) = (0,0) is ROSE, (479,719) is GOLD; rest stays CARD */
    g_bg[0] = UI_COL_ROSE;
    g_bg[(size_t)719 * UI_THEME_W + 479] = UI_COL_GOLD;

    /* black ink at logical (0,0), (10,20), (479,719) */
    i1_set_black(0, 0);
    i1_set_black(10, 20);
    i1_set_black(479, 719);

    ui_bg_compose_native(g_i1, g_bg, g_native);

    /* physical (dx, dy) = (719 - sy, sx): ink overwrites the background there */
    assert(g_native[(size_t)0 * 720 + 719] == UI_COL_INK);    /* logical (0,0) */
    assert(g_native[(size_t)10 * 720 + 699] == UI_COL_INK);   /* logical (10,20) */
    assert(g_native[(size_t)479 * 720 + 0] == UI_COL_INK);    /* logical (479,719) */

    /* a non-ink logical pixel lands at the same physical mapping with its bg colour */
    g_bg[(size_t)100 * UI_THEME_W + 37] = UI_COL_ROSE;        /* logical (37,100) */
    ui_bg_compose_native(g_i1, g_bg, g_native);
    assert(g_native[(size_t)37 * 720 + (719 - 100)] == UI_COL_ROSE);
    assert(g_native[(size_t)0 * 720 + (719 - 0)] == UI_COL_INK); /* ink still wins at (0,0) */

    /* the whole frame is covered exactly once: only CARD / ROSE / INK appear */
    int ink = 0, rose = 0, card = 0;
    for (size_t i = 0; i < sizeof(g_native); i++)
    {
        uint8_t v = g_native[i];
        assert(v == UI_COL_INK || v == UI_COL_CARD || v == UI_COL_ROSE);
        ink += (v == UI_COL_INK);
        rose += (v == UI_COL_ROSE);
        card += (v == UI_COL_CARD);
    }
    assert(ink == 3);
    assert(rose == 1);
    assert(card == (int)sizeof(g_native) - 4);

    /* null args are ignored safely */
    ui_bg_compose_native(NULL, g_bg, g_native);
    ui_bg_compose_native(g_i1, NULL, g_native);
    ui_bg_compose_native(g_i1, g_bg, NULL);
}

/* ---- dump palette for run.py comparison with convert.js ---- */
static void dump_palette(void)
{
    for (int i = 0; i < 64; i++)
    {
        printf("%d %06X\n", i, (unsigned)ui_theme_rgb((uint8_t)i));
    }
}

/* ---- boot page mascot RLE blit (ui_boot_bear.c) ---- */
static void test_boot_bear(void)
{
    ui_canvas_t c = { g_frame, UI_THEME_W, UI_THEME_H };
    const int ox = UI_BOOT_BEAR_INSET_X;
    const int oy = UI_BOOT_BEAR_INSET_Y;

    assert(UI_BOOT_BEAR_W == 120 && UI_BOOT_BEAR_H == 120);
    assert(ox == 180 && oy == 238);

    memset(g_frame, 0xEE, sizeof(g_frame));
    ui_boot_bear_paint(&c, ox, oy);

    /* transparent corners leave the card yellow; interior carries the 4 fill colors */
    assert(at(g_frame, ox + 3, oy + 3) == UI_COL_CARD);
    assert(at(g_frame, ox + 116, oy + 116) == UI_COL_CARD);
    assert(at(g_frame, ox + 48, oy + 56) == UI_COL_BOARD);
    assert(at(g_frame, ox + 21, oy + 41) == UI_COL_PAPER);
    assert(at(g_frame, ox + 54, oy + 69) == 12);
    assert(at(g_frame, ox + 40, oy + 62) == UI_COL_INK);
    assert(at(g_frame, ox + 78, oy + 62) == UI_COL_INK);

    /* nothing outside the 120x120 tile is touched */
    assert(at(g_frame, ox - 1, oy) == 0xEE);
    assert(at(g_frame, ox + UI_BOOT_BEAR_W, oy) == 0xEE);
    assert(at(g_frame, ox, oy - 1) == 0xEE);
    assert(at(g_frame, ox, oy + UI_BOOT_BEAR_H) == 0xEE);

    /* RLE must cover all 14400 pixels: count non-sentinel pixels inside the tile */
    int painted = 0;
    for (int y = 0; y < UI_BOOT_BEAR_H; y++)
        for (int x = 0; x < UI_BOOT_BEAR_W; x++)
            if (at(g_frame, ox + x, oy + y) != 0xEE)
                painted++;
    assert(painted == UI_BOOT_BEAR_W * UI_BOOT_BEAR_H);

    /* guard against null */
    ui_boot_bear_paint(NULL, ox, oy);
    ui_boot_bear_paint(&c, -1000, -1000);   /* completely off-canvas: must not crash */
}

int main(int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "--dump-palette") == 0)
    {
        dump_palette();
        return 0;
    }
    test_palette();
    test_mono_base();
    test_draw8();
    test_ink_text();
    test_bg_menu();
    test_bg_sleep();
    test_bg_boot();
    test_compose_native();
    test_boot_bear();
    puts("host_ink_ui: all checks passed");
    return 0;
}
