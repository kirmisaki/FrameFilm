#!/usr/bin/env python3
"""Generate compact 1-bpp UI fonts for the Ark and Ink skins.

Ink uses its own display face (assets/fonts/faceted-silken.ttf, glyphs missing
from it fall back to Source Han Sans CN Bold); Ark keeps Source Han Sans CN.

One firmware project (frame_film_ark) compiles two UI skins at build time
(CONFIG_FILM_UI_INK), so every requested font set is emitted side by side:
  ark n4r2 / ark n16r8 : ui_fonts_body*.c, ui_fonts_title*.c
  ink n4r2 / ink n16r8 : ui_fonts_body_ink*.c, ui_fonts_title_ink*.c (adds 84px)
  + ui_fonts_wallet.c shared by both NFC builds.
film_ui/CMakeLists.txt picks exactly one set for the active configuration.
"""
import argparse
import re
import struct
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "firmware/frame_film_ark"
BODY = ROOT / "assets/fonts/NotoSansCJKsc-Bold.otf"
TITLE = ROOT / "assets/fonts/NotoSansCJKsc-Bold.otf"
INK = ROOT / "assets/fonts/faceted-silken.ttf"
# 24/36px 标题字体只在中文界面使用（英文走 Montserrat），故不保留英文小写字母。
# 只收录实际用到的字：全量收录（约 458 字形）会给固件多加约 107KB，
# 直接撑爆 n4r2 的 1900K app 分区（CI 会报 ota_0/ota_1 overflow）。
# 分两份：框架/常驻 app 用的字两个变体都要，宠物 app 的标题字只进 n16r8。
# 24px：主菜单条目名 + 喔Ink 页面六个状态标题
#       （正在检测墨水屏 / 墨水屏在线 / 正在接收图片 / 正在刷新屏幕 / 刷新完成 / 刷新失败）；
#       n16r8 另有 喂食 / 正餐 / 零食 / 猜大小 / 宠物状态 / 已离开 / 游戏页动态文本
# 36px：通行证页主字「通行证」、休眠页「已休眠」、喔Ink 大号百分比（数字 + %）；
#       n16r8 另有 TAMAGO、游戏结果「本局 猜中/猜错」
# 新增 app_font_title / app_font_hero 文案时，把新字的补进对应的表（漏字不会报错，
# 上屏时只会缺字形）。
LARGE_TEXT = {
    24: " 图片通行证模板时钟动图设置卡包宠物游戏",
    36: " 通行证已休眠系统设置",
}
LARGE_TEXT_NFC = {
    24: "喂食正餐零食猜大小状态已离开得分第▲▼0123456789/喔Ink"
        "正在检测墨水屏幕线接收图片刷新完成失败",
    36: "本局猜中错TAMAGO0123456789%",
}
# Ink 墨水屏冰箱贴皮肤：84px 主菜单大标题（仅中文 app 名）与 24px 的编号 /「确认进入」/「可进入」。
INK_LARGE_TEXT = {
    24: "确认进入可0123456789",
    84: " 图片通行证模板时钟动图设置游戏开张中啦",
}
INK_LARGE_TEXT_NFC = {
    24: "",
    84: "卡包宠物喔Ink",
}
TOKEN = re.compile(r'"(?:\\.|[^"\\])*"|//[^\n]*|/\*.*?\*/', re.S)

# 只在带 NFC 的 n16r8 固件里编译的 app：它们的中文文案不该进 n4r2 的正文子集，
# 否则 n4r2 的 1900K app 分区会被挤爆（约 10KB）。
# gb 不在其中：GB 模拟器由 ARK_HAS_GB 控制，n4r2 也编，界面文案必须是中文。
NFC_ONLY_APPS = {"wallet", "tamago", "woink"}


def characters(ui: str, include_nfc: bool = True) -> list[int]:
    """Keep the original page, shell and app sources; include core UI strings.

    Classic scans pages/*.c only; Ink scans pages/ink/*.c plus the shared
    pages/app_settings.c, so each skin keeps its own exact glyph subset.
    """
    app = PROJECT / "components/film_app"
    pages = app / "pages"
    chars = set(range(32, 127))
    chars.update(map(ord, "—℃"))
    if ui == "ink":
        files = list((pages / "ink").glob("*.c")) + [pages / "app_settings.c"]
    else:
        files = list(pages.glob("*.c"))
    files += list((app / "core").glob("*.c"))
    files += list((app / "core").glob("*.h"))
    files += list((app / "apps").glob("*/app_*.c"))
    files += list((app / "apps").glob("*/app_*.h"))
    if not include_nfc:
        files = [p for p in files if p.parts[-2] not in NFC_ONLY_APPS]
    for path in files:
        for match in TOKEN.finditer(path.read_text(encoding="utf-8")):
            literal = match.group()
            if literal.startswith('"'):
                chars.update(ord(c) for c in literal if 127 < ord(c) < 65536)
    return sorted(chars)


def common_chinese() -> set[int]:
    """GB2312 level-1: the 3755 most common hanzi, for user-supplied card names."""
    chars = set()
    for high in range(0xB0, 0xD8):
        for low in range(0xA1, 0xFF):
            try:
                chars.add(ord(bytes((high, low)).decode("gb2312")))
            except UnicodeDecodeError:
                pass
    return chars


def font_codepoints(path: Path) -> set[int]:
    """Unicode code points mapped by a TrueType/OpenType font's cmap.

    Only formats 4 and 12 are needed (BMP and full Unicode); keeping this
    parser local avoids depending on fontTools for regeneration.
    """
    data = Path(path).read_bytes()
    num_tables = struct.unpack_from(">H", data, 4)[0]
    cmap_offset = None
    for index in range(num_tables):
        tag, _, offset, _ = struct.unpack_from(">4sIII", data, 12 + index * 16)
        if tag == b"cmap":
            cmap_offset = offset
            break
    if cmap_offset is None:
        return set()
    subtable_count = struct.unpack_from(">H", data, cmap_offset + 2)[0]
    codepoints: set[int] = set()
    for index in range(subtable_count):
        platform, encoding, sub_offset = struct.unpack_from(
            ">HHI", data, cmap_offset + 4 + index * 8
        )
        if platform not in (0, 3) or (platform == 3 and encoding not in (0, 1, 10)):
            continue
        at = cmap_offset + sub_offset
        fmt = struct.unpack_from(">H", data, at)[0]
        if fmt == 4:
            seg_x2 = struct.unpack_from(">H", data, at + 6)[0]
            seg_count = seg_x2 // 2
            ends_at = at + 14
            starts_at = ends_at + seg_x2 + 2
            deltas_at = starts_at + seg_x2
            ranges_at = deltas_at + seg_x2
            for seg in range(seg_count):
                end = struct.unpack_from(">H", data, ends_at + seg * 2)[0]
                start = struct.unpack_from(">H", data, starts_at + seg * 2)[0]
                delta = struct.unpack_from(">h", data, deltas_at + seg * 2)[0]
                range_offset = struct.unpack_from(">H", data, ranges_at + seg * 2)[0]
                for cp in range(start, end + 1):
                    if cp == 0xFFFF:
                        continue
                    if range_offset == 0:
                        glyph_id = (cp + delta) & 0xFFFF
                    else:
                        addr = ranges_at + seg * 2 + range_offset + (cp - start) * 2
                        glyph_id = struct.unpack_from(">H", data, addr)[0]
                        if glyph_id:
                            glyph_id = (glyph_id + delta) & 0xFFFF
                    if glyph_id:
                        codepoints.add(cp)
        elif fmt == 12:
            group_count = struct.unpack_from(">I", data, at + 12)[0]
            for group in range(group_count):
                start, end, _ = struct.unpack_from(">III", data, at + 16 + group * 12)
                codepoints.update(range(start, end + 1))
    return codepoints


class FontSource:
    """Rasterisation face; characters absent from a primary fall back per glyph."""

    def __init__(self, path: Path, fallback: "FontSource | None" = None):
        self.path = path
        self.fallback = fallback
        # Single-face sources keep rasterising every requested character as
        # before; only a primary+fallback pair needs the cmap coverage check.
        self.codepoints = font_codepoints(path) if fallback is not None else None
        self._fonts: dict[int, ImageFont.FreeTypeFont] = {}

    def font_for(self, pixels: int, codepoint: int) -> ImageFont.FreeTypeFont:
        if (self.codepoints is not None and self.fallback is not None
                and codepoint not in self.codepoints):
            return self.fallback.font_for(pixels, codepoint)
        font = self._fonts.get(pixels)
        if font is None:
            font = ImageFont.truetype(str(self.path), pixels)
            self._fonts[pixels] = font
        return font


def emit_font(name: str, source: FontSource, pixels: int,
              chars: list[int], line: int, cap: int,
              base_line: int = 4) -> tuple[str, int]:
    bitmap = bytearray()
    descriptors = ["    {0},"]
    for codepoint in chars:
        char = chr(codepoint)
        font = source.font_for(pixels, codepoint)
        x0, y0, x1, y1 = font.getbbox(char, anchor="ls")
        width, height = x1 - x0, y1 - y0
        image = Image.new("L", (max(1, width), max(1, height)))
        ImageDraw.Draw(image).text(
            (-x0, -y0), char, font=font, fill=255, anchor="ls"
        )
        packed = bytearray((width * height + 7) // 8)
        for index, value in enumerate(image.tobytes()[:width * height]):
            if value >= 128:
                packed[index // 8] |= 0x80 >> (index % 8)
        descriptors.append(
            "    {.bitmap_index = %d, .adv_w = %d, .box_w = %d, "
            ".box_h = %d, .ofs_x = %d, .ofs_y = %d}, /* U+%04X */"
            % (len(bitmap), round(font.getlength(char) * 16), width,
               height, x0, -y1, codepoint)
        )
        bitmap.extend(packed)
    prefix = f"font_{name}"
    rows = [
        "    " + ", ".join(f"0x{v:02x}" for v in bitmap[i:i + 16]) + ","
        for i in range(0, len(bitmap), 16)
    ]
    offsets = ", ".join(str(codepoint - chars[0]) for codepoint in chars)
    source = f"""
static const uint8_t {prefix}_bitmap[] = {{
{chr(10).join(rows)}
}};
static const lv_font_fmt_txt_glyph_dsc_t {prefix}_glyphs[] = {{
{chr(10).join(descriptors)}
}};
static const uint16_t {prefix}_unicodes[] = {{{offsets}}};
static const lv_font_fmt_txt_cmap_t {prefix}_cmap[] = {{{{
    .range_start = {chars[0]}, .range_length = {chars[-1] - chars[0] + 1},
    .glyph_id_start = 1, .unicode_list = {prefix}_unicodes,
    .list_length = {len(chars)}, .type = LV_FONT_FMT_TXT_CMAP_SPARSE_TINY
}}}};
static const lv_font_fmt_txt_dsc_t {prefix}_dsc = {{
    .glyph_bitmap = {prefix}_bitmap, .glyph_dsc = {prefix}_glyphs,
    .cmaps = {prefix}_cmap, .cmap_num = 1, .bpp = 1,
    .bitmap_format = LV_FONT_FMT_TXT_PLAIN, .stride = 0
}};
const lv_font_t ui_font_{name} = {{
    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,
    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,
    .line_height = {line}, .base_line = {base_line},
    .cap_height = {cap}, .x_height = {cap * 2 // 3},
    .subpx = LV_FONT_SUBPX_NONE, .kerning = LV_FONT_KERNING_NONE,
    .static_bitmap = 1, .underline_position = -2,
    .underline_thickness = 1, .dsc = &{prefix}_dsc
}};
"""
    return source, len(bitmap)


def header(desc: str, extra: str | None = None) -> str:
    return (
        "/* Generated by tools/ark-font/gen_fonts.py; do not edit.\n"
        f" * {desc}\n"
        + (f" * {extra}\n" if extra else "")
        + " * Adobe SIL OFL 1.1; license: tools/ark-font/OFL.txt.\n"
        " * 1-bpp, threshold 128, native-size packed rows. */\n"
        '#include "ui_fonts.h"\n'
    )


INK_NOTE = ("Ink face: Faceted Silken Display (assets/fonts/faceted-silken.ttf); "
            "glyphs missing from it fall back to Source Han Sans CN Bold.")


def build(args) -> dict[Path, str]:
    ui_src = PROJECT / "components/film_ui/src"
    outputs: dict[Path, str] = {}
    ark_body = FontSource(args.body_font)
    ink_body = FontSource(args.ink_font, FontSource(args.body_font))
    ark_title = FontSource(args.title_font)
    ink_title = FontSource(args.ink_font, FontSource(args.title_font))

    def body_fonts(chars: list[int], desc: str, tag: str,
                   source: FontSource, extra: str | None = None) -> str:
        output = header(desc, extra)
        for name, pixels, line, cap in (
            (14, 16, 18, 14),
            (18, 18, 22, 18),
        ):
            source_text, count = emit_font(name, source, pixels, chars, line, cap)
            output += source_text
            print(f"[{tag}] ui_font_{name}: {len(chars)} glyphs, {count} bitmap bytes")
        return output

    # 正文 14/18px 分四份（UI × NFC）；不带 NFC 的 n4r2 不收录 wallet / tamago 的文案。
    chars = {
        ("ark", False): characters("ark", include_nfc=False),
        ("ark", True): characters("ark", include_nfc=True),
        ("ink", False): characters("ink", include_nfc=False),
        ("ink", True): characters("ink", include_nfc=True),
    }
    body_files = {
        ("ark", False): "ui_fonts_body.c",
        ("ark", True): "ui_fonts_body_nfc.c",
        ("ink", False): "ui_fonts_body_ink.c",
        ("ink", True): "ui_fonts_body_ink_nfc.c",
    }
    for (ui, nfc), filename in body_files.items():
        variant = "n16r8" if nfc else "n4r2"
        if ui == "ink":
            outputs[ui_src / filename] = body_fonts(
                chars[(ui, nfc)],
                f"Faceted Silken Display + Source Han Sans CN Bold 16/18px body subsets ({ui} {variant}).",
                f"{ui} {variant}", ink_body, INK_NOTE,
            )
        else:
            outputs[ui_src / filename] = body_fonts(
                chars[(ui, nfc)],
                f"Source Han Sans CN Bold 16/18px body subsets ({ui} {variant}).",
                f"{ui} {variant}", ark_body,
            )

    # (pixels, line_height, cap_height, base_line)
    # base_line 是"基线到行底的距离"；中文字形下伸部（如「片」「通」）会落到基线
    # 以下 9px（84px 字号）。base_line 保持 4 时，这些字会伸出 line_height 被裁掉
    # 下边缘 —— 所以 84px 标题单独用 10，给下伸部留 1px。
    ark_sizes = [(24, 24, 28, 24, 4), (36, 36, 40, 36, 4)]
    ink_sizes = ark_sizes + [(84, 84, 90, 84, 10)]

    def title_chars(table: dict[int, str]) -> dict[int, list[int]]:
        return {pixels: sorted({ord(c) for c in text}) for pixels, text in table.items()}

    ark_base = title_chars(LARGE_TEXT)
    ark_nfc = {pixels: sorted(set(ark_base.get(pixels, [])) |
                             {ord(c) for c in LARGE_TEXT_NFC.get(pixels, "")})
               for pixels in set(ark_base) | set(LARGE_TEXT_NFC)}
    ink_base_text = {pixels: LARGE_TEXT.get(pixels, "") + INK_LARGE_TEXT.get(pixels, "")
                     for pixels in set(LARGE_TEXT) | set(INK_LARGE_TEXT)}
    ink_nfc_text = {}
    for pixels in set(LARGE_TEXT) | set(LARGE_TEXT_NFC) | set(INK_LARGE_TEXT) | set(INK_LARGE_TEXT_NFC):
        ink_nfc_text[pixels] = (LARGE_TEXT.get(pixels, "") + LARGE_TEXT_NFC.get(pixels, "")
                                + INK_LARGE_TEXT.get(pixels, "") + INK_LARGE_TEXT_NFC.get(pixels, ""))
    ink_base = title_chars(ink_base_text)
    ink_nfc = title_chars(ink_nfc_text)

    title_sets = [
        ("ark", False, ark_base, ark_sizes, "ui_fonts_title.c"),
        ("ark", True, ark_nfc, ark_sizes, "ui_fonts_title_nfc.c"),
        ("ink", False, ink_base, ink_sizes, "ui_fonts_title_ink.c"),
        ("ink", True, ink_nfc, ink_sizes, "ui_fonts_title_ink_nfc.c"),
    ]
    for ui, nfc, table, sizes, filename in title_sets:
        variant = "n16r8" if nfc else "n4r2"
        desc_sizes = "/".join(str(pixels) for pixels, *_ in sizes)
        is_ink = ui == "ink"
        if is_ink:
            output = header(
                f"Faceted Silken Display + Source Han Sans CN Bold {desc_sizes}px "
                f"title subsets ({ui} {variant}).",
                INK_NOTE,
            )
        else:
            output = header(
                f"Source Han Sans CN Bold {desc_sizes}px title subsets ({ui} {variant})."
            )
        title_source = ink_title if is_ink else ark_title
        for name, pixels, line, cap, base_line in sizes:
            source, count = emit_font(name, title_source, pixels,
                                      table.get(pixels, []), line, cap, base_line)
            output += source
            print(f"[{ui} {variant}] ui_font_{name}: {len(table.get(pixels, []))} glyphs, "
                  f"{count} bitmap bytes")
        outputs[ui_src / filename] = output

    # 卡包卡名字库：GB2312 一级字 + 两套 UI 正文用字，两边共用一份。
    wallet_chars = sorted(set(chars[("ark", True)]) | set(chars[("ink", True)]) | common_chinese())
    wallet_output = (
        "/* Generated by tools/ark-font/gen_fonts.py; do not edit.\n"
        " * Wallet card-name font: Source Han Sans CN Bold 18px + GB2312 level-1 hanzi.\n"
        " * Built only when CONFIG_ARK_HAS_NFC is on (card names are user supplied).\n"
        " * Adobe SIL OFL 1.1; license: tools/ark-font/OFL.txt.\n"
        " * 1-bpp, threshold 128, native-size packed rows. */\n"
        '#include "ui_fonts.h"\n'
    )
    source, count = emit_font("wallet_name", ark_body, 18, wallet_chars, 22, 18)
    wallet_output += source
    print(f"ui_font_wallet_name: {len(wallet_chars)} glyphs, {count} bitmap bytes")
    outputs[ui_src / "ui_fonts_wallet.c"] = wallet_output
    return outputs


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check generated output")
    parser.add_argument("--body-font", type=Path, default=BODY)
    parser.add_argument("--title-font", type=Path, default=TITLE)
    parser.add_argument("--ink-font", type=Path, default=INK,
                        help="Ink skin display face; Ark keeps the Source Han fonts")
    args = parser.parse_args()
    for path in (args.body_font, args.title_font, args.ink_font):
        if not path.is_file():
            parser.error(f"Font not found: {path}")

    outputs = build(args)
    if args.check:
        for path, text in outputs.items():
            if not path.exists() or path.read_text(encoding="utf-8") != text:
                raise SystemExit(f"{path.name} is stale; run gen_fonts.py")
    else:
        for path, text in outputs.items():
            path.write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
