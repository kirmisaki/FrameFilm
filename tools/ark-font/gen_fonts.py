#!/usr/bin/env python3
"""Generate compact 1-bpp UI fonts from official Source Han Sans CN.

Supports both firmware projects:
  ark  frame_film_ark (default, original behaviour)
  ink  frame_film_ink (fake-color pass UI: adds 84px app-name font and new labels)
"""
import argparse
import re
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[2]
PROJECTS = {
    "ark": ROOT / "firmware/frame_film_ark",
    "ink": ROOT / "firmware/frame_film_ink",
}
BODY = ROOT / "assets/fonts/NotoSansCJKsc-Bold.otf"
TITLE = ROOT / "assets/fonts/NotoSansCJKsc-Bold.otf"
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
    36: " 通行证已休眠",
}
LARGE_TEXT_NFC = {
    24: "喂食正餐零食猜大小状态已离开得分第▲▼0123456789/喔Ink"
        "正在检测墨水屏幕线接收图片刷新完成失败",
    36: "本局猜中错TAMAGO0123456789%",
}
# frame_film_ink：假彩色通行证主菜单的 84px 大标题（仅中文 app 名）与
# 24px 的编号 / 「确认进入」/「可进入」。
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
# gb 不在其中：GB 模拟器由 INK_HAS_GB 控制，n4r2 也编，界面文案必须是中文，
# 它的 ROM 文件名则按变体换字体（n16r8 用 wallet 字库，n4r2 用 UNSCII）。
NFC_ONLY_APPS = {"wallet", "tamago", "woink"}


def characters(project: Path, include_nfc: bool = True) -> list[int]:
    """Keep the original page, shell and app sources; include core UI strings."""
    app = project / "components/film_app"
    chars = set(range(32, 127))
    chars.update(map(ord, "—℃"))
    files = list((app / "pages").glob("*.c"))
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


def emit_font(name: str, font_path: Path, pixels: int,
              chars: list[int], line: int, cap: int,
              base_line: int = 4) -> tuple[str, int]:
    font = ImageFont.truetype(str(font_path), pixels)
    bitmap = bytearray()
    descriptors = ["    {0},"]
    for codepoint in chars:
        char = chr(codepoint)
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


def header(desc: str, tag: str = "ARK", nfc_macro: str = "CONFIG_ARK_HAS_NFC") -> str:
    return (
        "/* Generated by tools/ark-font/gen_fonts.py; do not edit.\n"
        f" * {desc}\n"
        " * Adobe SIL OFL 1.1; license: tools/ark-font/OFL.txt.\n"
        " * 1-bpp, threshold 128, native-size packed rows. */\n"
        '#include "ui_fonts.h"\n'
    )


def build_project(project: Path, ink: bool, args) -> dict[Path, str]:
    ui_src = project / "components/film_ui/src"
    body_out = ui_src / "ui_fonts_body.c"
    body_nfc_out = ui_src / "ui_fonts_body_nfc.c"
    title_out = ui_src / "ui_fonts_title.c"
    title_nfc_out = ui_src / "ui_fonts_title_nfc.c"
    wallet_out = ui_src / "ui_fonts_wallet.c"

    all_chars = characters(project)
    base_chars = characters(project, include_nfc=False)

    def body_fonts(chars: list[int], desc: str, tag: str) -> str:
        output = header(desc)
        for name, pixels, line, cap in (
            (14, 16, 18, 14),
            (18, 18, 22, 18),
        ):
            source, count = emit_font(name, args.body_font, pixels, chars, line, cap)
            output += source
            print(f"[{tag}] ui_font_{name}: {len(chars)} glyphs, {count} bitmap bytes")
        return output

    # 正文 14/18px 分两份，由 CMake 按 CONFIG_*_HAS_NFC 选择：
    # 不带 NFC 的 n4r2 不收录 wallet / tamago 的文案（它们的页面根本不会被编译），
    # 这样 1900K 的 app 分区才装得下。
    outputs = {
        body_out: body_fonts(base_chars, "Source Han Sans CN Bold 16/18px body subsets (n4r2).",
                             "n4r2"),
        body_nfc_out: body_fonts(all_chars, "Source Han Sans CN Bold 16/18px body subsets (n16r8).",
                                 "n16r8"),
    }

    # Title fonts are separate generated files so the two variants can
    # be maintained independently without conditional code in the body font.
    #
    # 字符集 = 中文界面实际用到的那批字（见 LARGE_TEXT / LARGE_TEXT_NFC），
    # 不跟随正文全量扫描：全量会让 n4r2 的 1900K 分区溢出（约多 107KB）。
    # (pixels, line_height, cap_height, base_line)
    # base_line 是"基线到行底的距离"；中文字形下伸部（如「片」「通」）会落到基线
    # 以下 9px（84px 字号）。base_line 保持 4 时，这些字会伸出 line_height 被裁掉
    # 下边缘 —— 所以 84px 标题单独用 10，给下伸部留 1px。
    sizes = [(24, 24, 28, 24, 4), (36, 36, 40, 36, 4)]
    if ink:
        sizes.append((84, 84, 90, 84, 10))

    def title_fonts(extra: dict, desc: str, tag: str) -> str:
        output = header(desc)
        table = {pixels: {ord(c) for c in text} for pixels, text in extra.items()}
        for name, pixels, line, cap, base_line in sizes:
            chars = sorted(table.get(name, set()))
            if not chars:
                continue
            source, count = emit_font(name, args.title_font, pixels, chars, line, cap,
                                      base_line)
            output += source
            print(f"[{tag}] ui_font_{name}: {len(chars)} glyphs, {count} bitmap bytes")
        return output

    base_extra = {pixels: LARGE_TEXT.get(pixels, "") for pixels in set(LARGE_TEXT)}
    nfc_extra = {pixels: LARGE_TEXT.get(pixels, "") + LARGE_TEXT_NFC.get(pixels, "")
                 for pixels in set(LARGE_TEXT) | set(LARGE_TEXT_NFC)}
    suffix = "n4r2"
    desc_suffix = "24/36px"
    if ink:
        for pixels, text in INK_LARGE_TEXT.items():
            base_extra[pixels] = base_extra.get(pixels, "") + text
            nfc_extra[pixels] = nfc_extra.get(pixels, "") + text
        for pixels, text in INK_LARGE_TEXT_NFC.items():
            nfc_extra[pixels] = nfc_extra.get(pixels, "") + text
        desc_suffix = "24/36/84px"
    outputs[title_out] = title_fonts(
        base_extra, f"Source Han Sans CN Bold {desc_suffix} title subsets ({suffix}).", "n4r2")
    outputs[title_nfc_out] = title_fonts(
        nfc_extra, f"Source Han Sans CN Bold {desc_suffix} title subsets (n16r8).", "n16r8")

    wallet_chars = sorted(set(all_chars) | common_chinese())
    nfc_macro = "CONFIG_INK_HAS_NFC" if ink else "CONFIG_ARK_HAS_NFC"
    wallet_output = (
        "/* Generated by tools/ark-font/gen_fonts.py; do not edit.\n"
        " * Wallet card-name font: Source Han Sans CN Bold 18px + GB2312 level-1 hanzi.\n"
        f" * Built only when {nfc_macro} is on (card names are user supplied).\n"
        " * Adobe SIL OFL 1.1; license: tools/ark-font/OFL.txt.\n"
        " * 1-bpp, threshold 128, native-size packed rows. */\n"
        '#include "ui_fonts.h"\n'
    )
    source, count = emit_font("wallet_name", args.body_font, 18,
                              wallet_chars, 22, 18)
    wallet_output += source
    print(f"ui_font_wallet_name: {len(wallet_chars)} glyphs, {count} bitmap bytes")
    outputs[wallet_out] = wallet_output
    return outputs


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true", help="check generated output")
    parser.add_argument("--target", choices=["ark", "ink", "both"], default="ark",
                        help="which firmware project to generate for (default: ark)")
    parser.add_argument("--body-font", type=Path, default=BODY)
    parser.add_argument("--title-font", type=Path, default=TITLE)
    args = parser.parse_args()
    for path in (args.body_font, args.title_font):
        if not path.is_file():
            parser.error(f"Font not found: {path}")

    targets = ["ark", "ink"] if args.target == "both" else [args.target]
    outputs: dict[Path, str] = {}
    for target in targets:
        print(f"=== {target} ===")
        outputs.update(build_project(PROJECTS[target], target == "ink", args))

    if args.check:
        for path, text in outputs.items():
            if not path.exists() or path.read_text(encoding="utf-8") != text:
                raise SystemExit(f"{path.name} is stale; run gen_fonts.py")
    else:
        for path, text in outputs.items():
            path.write_text(text, encoding="utf-8", newline="\n")


if __name__ == "__main__":
    main()
