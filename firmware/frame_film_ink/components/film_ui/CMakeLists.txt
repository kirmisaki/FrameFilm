set(srcs "src/ui_core.c"
         "src/ui_display.c"
         "src/ui_assets.c"
         "src/ui_defaults.c"      # 由 tools/ui-assets/gen_ui_assets.py 生成
         "src/ui_boot_logo.c"     # 由 tools/ui-assets/gen_boot_logo.cjs 生成
         "src/ui_boot_typography.c" # 固定标题图形，不嵌入字体文件
         # frame_film_ink 假彩色通行证 UI：主题色板 / 8bpp 画布 / 彩底生成 / 烘焙点阵字
         "src/ui_theme.c"
         "src/ui_draw8.c"
         "src/ui_ink_text.c"
         "src/ui_ink_text_data.c" # 由 tools/ark-font/gen_ink_text.py 生成
         "src/ui_bg.c"
         "src/ui_boot_bear.c"    # 由 tools/ui-assets/gen_ink_boot_icon.py 生成
         )

# 正文 14/18px 与标题 24/36px 字库按变体分两份（同符号，二选一）：
# n16r8 含 wallet/tamago 文案，n4r2 只收录框架与常驻 app 用到的字，
# 否则 1900K 的 app 分区装不下。均由 tools/ark-font/gen_fonts.py 生成。
if(CONFIG_INK_HAS_NFC)
    list(APPEND srcs "src/ui_fonts_body_nfc.c" "src/ui_fonts_title_nfc.c")
else()
    list(APPEND srcs "src/ui_fonts_body.c" "src/ui_fonts_title.c")
endif()

if(CONFIG_INK_HAS_NFC)
    list(APPEND srcs "src/ui_fonts_wallet.c") # 由 tools/ark-font/gen_fonts.py 生成
endif()

set(public_include "inc")

set(requires lvgl film_hal film_sys esp_timer)

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${public_include}
                       REQUIRES ${requires}
                      )
