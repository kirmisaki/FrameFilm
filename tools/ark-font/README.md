# Ark / Ink UI fonts

The firmware uses generated, compact 1-bpp font files in `firmware/frame_film_ark/components/film_ui/src/`:

| File | LVGL symbols | Scope |
| --- | --- | --- |
| `ui_fonts_body.c` | `ui_font_14`, `ui_font_18` | Ark UI (classic), n4r2: printable ASCII + non-ASCII literals of the classic pages and always-built apps |
| `ui_fonts_body_nfc.c` | `ui_font_14`, `ui_font_18` | Ark UI, n16r8: same, plus every string literal of the NFC-only apps (`wallet`, `tamago`) |
| `ui_fonts_title.c` | `ui_font_24`, `ui_font_36` | Ark UI, n4r2 title subsets (menu names, "已休眠", "通行证") |
| `ui_fonts_title_nfc.c` | `ui_font_24`, `ui_font_36` | Ark UI, n16r8: the same plus the pet app's title/hero strings |
| `ui_fonts_body_ink.c` | `ui_font_14`, `ui_font_18` | Ink UI (fake-color pass), n4r2: literals of `pages/ink/*` + `pages/app_settings.c` |
| `ui_fonts_body_ink_nfc.c` | `ui_font_14`, `ui_font_18` | Ink UI, n16r8: same, plus the NFC-only apps' literals |
| `ui_fonts_title_ink.c` | `ui_font_24`, `ui_font_36`, `ui_font_84` | Ink UI, n4r2 title subsets (adds the 84 px pass-title glyphs `开张中啦` etc.) |
| `ui_fonts_title_ink_nfc.c` | `ui_font_24`, `ui_font_36`, `ui_font_84` | Ink UI, n16r8: the same plus the pet title/hero strings |
| `ui_fonts_wallet.c` | `ui_font_wallet_name` | n16r8 only; GB2312 level-1 card-name font |

`film_ui/CMakeLists.txt` picks the variant from the two compile-time switches:

- `CONFIG_FILM_UI_INK` (Kconfig choice `FILM_UI`: `ink` vs default `ark`) selects the `*_ink.c` / `*_ink_nfc.c` fonts; otherwise the classic files are used.
- `CONFIG_ARK_HAS_NFC` (n16r8 only) selects the `*_nfc.c` files; plain files are used on n4r2.

The four build configs are `sdkconfig_<ui>_<variant>` (`ui` = `ink` / `ark`, `variant` = `n4r2` / `n16r8`), built with `.\build.ps1 <ui> <variant>` or the `CMakePresets.json` presets `ink-n4r2` / `ink-n16r8` / `ark-n4r2` / `ark-n16r8`. All variants define the same LVGL symbols and are never compiled together. The split exists because n4r2's 1900K app partition cannot hold the NFC-only text (~10 KB at body sizes, ~3 KB at title sizes); the Ink fonts are separate because the Ink pages use different strings and an extra 84 px display font.

The generator rasterizes each skin's face at its native target size, with threshold 128 and no grayscale or scaling at runtime:

- **Ark** (`ui_fonts_body*.c` / `ui_fonts_title*.c`, plus shared `ui_fonts_wallet.c`) uses the official Adobe Source Han Sans CN Bold.
- **Ink** (`*_ink.c` / `*_ink_nfc.c`) uses the dedicated display face `assets/fonts/faceted-silken.ttf` (`Faceted Silken Display`). Its cmap covers Chinese, digits and CJK punctuation but no Latin letters, so characters missing from it (ASCII letters, `喔`, `帧`, `沌`, `籁`, `烊`, …) fall back per glyph to Source Han Sans CN Bold. Ark output is byte-for-byte unchanged by the Ink face.

| LVGL symbol | Source face | Raster size | Line height | Baseline |
| --- | --- | ---: | ---: | ---: |
| `ui_font_14` | Ink: Faceted Silken (fallback Source Han); Ark: Source Han Bold | 16 px | 18 px | 4 px |
| `ui_font_18` | same | 18 px | 22 px | 4 px |
| `ui_font_24` | same | 24 px | 28 px | 4 px |
| `ui_font_36` | same | 36 px | 40 px | 4 px |
| `ui_font_84` (Ink only) | Ink: Faceted Silken (fallback Source Han) | 84 px | 90 px | 10 px |

The 84 px Ink title uses `base_line = 10` instead of 4: Source Han glyphs (and the fallback `喔` in NFC builds) descend 9 px below the baseline, so a 4 px baseline pushes their lower edge past the 90 px line box and the label clips it. With 10, every glyph sits inside rows 6..89.

The 14 and 18 fonts collect printable ASCII and non-ASCII string literals from the UI pages, shell, core, and content apps, including settings options and clock labels. The 24 and 36 fonts retain explicit title subsets (`LARGE_TEXT` / `LARGE_TEXT_NFC` plus the Ink `LARGE_TEXT_INK` set in the generator) to keep firmware size small — when adding a string drawn with `app_font_title()` / `app_font_hero()` / `app_font_menu_name()` (or the Ink 84 px title), add its characters there. Regenerate after changing displayed text; the generated C files are committed so offline builds need no font files or Pillow.

The Ink sleep-card baked text (`ui_ink_text_data.c`, from `tools/ark-font/gen_ink_text.py`) also prefers Faceted Silken per table and falls back to Source Han when a table contains glyphs the display face lacks (`打烊`/date/`z`).

`ui_fonts_wallet.c` is the shared NFC card-name font: it adds all GB2312 level-1 characters (3755 common hanzi) at 18 px so wallet card names renamed over BLE can contain common Chinese. It is only compiled into NFC builds (`CONFIG_ARK_HAS_NFC`, i.e. n16r8); n4r2 keeps its 1900K app partition free of the extra ~210 KB. It stays Source Han Sans for both skins; Ink does not override it.

Download the official OTFs to `.output/ark/` (ignored by Git), or pass custom local paths:

- [SourceHanSansCN-Bold.otf](https://raw.githubusercontent.com/adobe-fonts/source-han-sans/release/SubsetOTF/CN/SourceHanSansCN-Bold.otf)
- [SourceHanSansCN-Medium.otf](https://raw.githubusercontent.com/adobe-fonts/source-han-sans/release/SubsetOTF/CN/SourceHanSansCN-Medium.otf)

```sh
py -3.12 tools/ark-font/gen_fonts.py
py -3.12 tools/ark-font/gen_fonts.py --check
py -3.12 tools/ark-font/gen_fonts.py --body-font /path/to/SourceHanSansCN-Bold.otf --title-font /path/to/SourceHanSansCN-Medium.otf
py -3.12 tools/ark-font/gen_fonts.py --ink-font /path/to/faceted-silken.ttf   # default is assets/fonts/faceted-silken.ttf
```

`--check` verifies all eight generated font files (four Ink + four classic, plus `ui_fonts_wallet.c`) against the current sources and character sets. The Source Han license is [OFL.txt](OFL.txt). The OTF files are local generation inputs and are not committed; `assets/fonts/faceted-silken.ttf` is committed for Ink.
