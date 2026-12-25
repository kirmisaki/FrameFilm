set(srcs "src/ui_core.c"
         "src/ui_display.c"
         "src/ui_assets.c"
         "src/ui_boot_logo.c"     # 由 tools/ui-assets/gen_boot_logo.cjs 生成
         "src/ui_boot_typography.c" # 固定标题图形，不嵌入字体文件
         )

# Ink 墨水屏冰箱贴皮肤专属：主题色板 / 8bpp 画布 / 彩底生成 / 烘焙点阵字 / 开机吉祥物
if(CONFIG_FILM_UI_INK)
    list(APPEND srcs
         "src/ui_theme.c"
         "src/ui_draw8.c"
         "src/ui_draw1.c"
         "src/ui_ink_text.c"
         "src/ui_ink_text_data.c" # 由 tools/ark-font/gen_ink_text.py 生成
         "src/ui_bg.c"
         "src/ui_boot_bear.c"     # 由 tools/ui-assets/gen_ink_boot_icon.py 生成
         "src/ui_ink_defaults.c"  # 由 tools/ui-assets/gen_ink_icons.py 生成
         )
else()
    # Ark 经典皮肤的内置图标（Ink 用自己的 ui_ink_defaults.c，不编这份）
    list(APPEND srcs "src/ui_defaults.c")
endif()

# 正文 14/18px 与标题 24/36px 字库按「UI × 变体」分套（同符号，四选一）：
# n16r8 含 wallet/tamago 文案，n4r2 只收录框架与常驻 app 用到的字，
# 否则 1900K 的 app 分区装不下；Ink 另带 84px 主菜单大标题。
# 均由 tools/ark-font/gen_fonts.py 生成。
if(CONFIG_FILM_UI_INK)
    if(CONFIG_ARK_HAS_NFC)
        list(APPEND srcs "src/ui_fonts_body_ink_nfc.c" "src/ui_fonts_title_ink_nfc.c")
    else()
        list(APPEND srcs "src/ui_fonts_body_ink.c" "src/ui_fonts_title_ink.c")
    endif()
else()
    if(CONFIG_ARK_HAS_NFC)
        list(APPEND srcs "src/ui_fonts_body_nfc.c" "src/ui_fonts_title_nfc.c")
    else()
        list(APPEND srcs "src/ui_fonts_body.c" "src/ui_fonts_title.c")
    endif()
endif()

if(CONFIG_ARK_HAS_NFC)
    list(APPEND srcs "src/ui_fonts_wallet.c") # 由 tools/ark-font/gen_fonts.py 生成
endif()

set(public_include "inc")

set(requires lvgl film_hal film_sys esp_timer)

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${public_include}
                       REQUIRES ${requires}
                      )
