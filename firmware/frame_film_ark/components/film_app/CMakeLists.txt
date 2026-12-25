# film_app 目录分层：
#   inc/       对外公共头（其他组件只应包含这里的东西：app_init.h / app_interface.h）
#   core/      框架核心：初始化、调度器、渲染抽象、状态栏外壳、开机行为参数
#   pages/     框架自带页面（不是内容 app）：开机画面 / 主菜单 / 系统设置 / 休眠卡
#   apps/<name>/ 内容 app：每个 app 一个文件夹，头文件与源文件同目录
# 开机 / 主菜单 / 休眠三个页面有两套皮肤：Classic 在原目录，Ink 在 pages/ink。
# 共用页面 app_settings.c 不区分皮肤；这里按 UI 开关只编其中一套。
if(CONFIG_FILM_UI_INK)
    set(page_srcs "pages/ink/app_boot.c" "pages/ink/app_menu.c" "pages/ink/app_sleep.c"
                  "pages/ink/app_clock.c")
    # Ink 时钟页自带钟面海报（不编 Ark 的计时仪表页与其 60px 数字字库，省 Flash）
    set(clock_srcs "")
else()
    set(page_srcs "pages/app_boot.c" "pages/app_menu.c" "pages/app_sleep.c")
    set(clock_srcs "apps/clock/app_clock.c" "apps/clock/font_clock_hero.c")
endif()

set(srcs "core/app_init.c"
         "core/app_manager.c"
         "core/app_render.c"
         "core/app_boot_cfg.c"
         "core/app_shell.c"
         "core/app_typography.c"
         ${page_srcs}
         "pages/app_settings.c"
         "apps/image/app_image.c"
         "apps/template/app_template.c"
         ${clock_srcs}
         "apps/animation/app_animation.c"
         "apps/pass/app_pass.c"
         )

set(public_include "inc")

# 各分组目录也加入包含路径：组件内部一律按**文件名**包含（如 "app_image.h"），
# 移动文件时无需逐个改 #include。
set(private_include "core"
                    "pages"
                    "apps/image"
                    "apps/template"
                    "apps/clock"
                    "apps/animation"
                    "apps/pass"
                    )

set(requires film_service film_hal film_sys film_ui)

# 需要 EMBED 进 flash 的二进制资源（当前只有宠物帧序列）
set(embed_files "")

if(CONFIG_ARK_HAS_NFC)
    list(APPEND srcs "apps/wallet/app_wallet.c" "apps/wallet/app_wallet_store.c")
    list(APPEND private_include "apps/wallet")
    # 电子宠物（n16r8）：状态动画用视频抽帧的 1-bit 序列，蛋/墓碑用程序化精灵兜底
    list(APPEND srcs "apps/tamago/app_tamago.c"
                     "apps/tamago/tamago_sprite.c"
                     "apps/tamago/tamago_frames.c")
    list(APPEND private_include "apps/tamago")
    list(APPEND srcs "apps/woink/app_woink.c")
    list(APPEND private_include "apps/woink")
    list(APPEND embed_files
         "apps/tamago/frames/frames_idle.bin"
         "apps/tamago/frames/frames_happy.bin"
         "apps/tamago/frames/frames_eat.bin"
         "apps/tamago/frames/frames_sick.bin"
         "apps/tamago/frames/frames_sleep.bin"
         "apps/tamago/frames/frames_evolve.bin")
endif()

if(CONFIG_ARK_SCREENSHOT)
    list(APPEND srcs "core/app_screenshot.c")
endif()

# Game Boy 模拟器：peanut-GB 单头文件库，列表页是普通 UI 页面。
# 与 NFC 无关（两变体都有 PSRAM 可跑），由 ARK_HAS_GB 单独开关；
# 文件名用哪套字库见 app_gb.c 的 gb_pg_font_name()。
if(CONFIG_ARK_HAS_GB)
    list(APPEND srcs "apps/gb/app_gb.c")
    list(APPEND private_include "apps/gb" "apps/gb/third_party")
endif()

idf_component_register(SRCS ${srcs}
                       INCLUDE_DIRS ${public_include} ${private_include}
                       REQUIRES ${requires}
                       EMBED_FILES ${embed_files}
                      )
