/*********************************************************************
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (c) 2026 kiritro
 *
 * FileName : /film_app/apps/gb/app_gb.c
 * Description: Game Boy 模拟器 app（UI 层 + 直绘切换，Ark 双变体，CONFIG_ARK_HAS_GB）
 *
 *   页面：ROM 选择页是普通 LVGL 页面，与主菜单共用外壳（状态栏 / 底部提示行）、
 *         字体与版式语汇（表头 + 弹性横线 + 序号、选中行实心反白、描边面板）。
 *         文案全部走 app_text()，跟随系统中英文切换。
 *   画面：选中 ROM 后调用 ui_core_pause() 把面板从 UI 层手里接过来，
 *         游戏帧由运行任务按 16.74ms 节拍 monofast 差分局刷；
 *         退出时 ui_core_resume() 让页面整屏重绘回来（约 3s 清场，与旧版一致）。
 *   内核：peanut-GB（MIT），逐行 LCD 回调攒成 160×144 索引帧，
 *         二值化 + 3x 整数放大到 480×432，居中送 hal_epd mono 快刷。
 *   控制：ForFilm 全屏手柄（BLE 0x75 → service_gamepad）；设备物理键负责列表导航。
 *   ROM：/sdcard/gb 目录下的 .gb / .gbc（ForFilm 上传走显式路径自动建目录）。
 *
 * 内存：大缓冲（frame/mono/cart-ram）走 PSRAM 动态分配，只在游戏进行期间占用
 * （列表页不占，跑 LVGL 页面只吃 UI 层自己的显存）；gb_s 内核结构留在内部 RAM
 * （逐指令高频访问，PSRAM 太慢）。
 *********************************************************************/

/*********************************************************************
 * INCLUDES
 */
/* peanut-GB 是第三方单头文件库，函数/参数未必全部用到；
 * 本工程开了较严的告警，这里放宽到只对本编译单元生效。 */
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"

#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "sys_cfg.h"        /* SYS_NFC_ENABLE：决定文件名用哪套字库 */
#include "sys_log.h"
#include "hal_epd.h"
#include "hal_input.h"      /* HAL_INPUT_HAS_BACK_KEY：决定操作说明写"返回键"还是"双击" */
#include "service_gamepad.h"
#include "service_monitor.h"    /* 游戏运行中禁止自动休眠 */

#include "app_render.h"
#include "app_interface.h"
#include "app_gb.h"         /* 渲染模式 / 参数 TAG（设置页共用同一份契约） */
#include "app_manager.h"    /* app_manager_post_ui_msg：页面上行到 app 任务 */
#include "app_shell.h"
#include "app_language.h"
#include "app_typography.h"

#include "ui_conf.h"        /* UI_LOGICAL_W / SHELL_BODY_* 的正文宽度推导 */
#include "ui_core.h"
#include "ui_ops.h"         /* app_ui_ops_t 完整定义（会带进 lvgl.h） */
#include "ui_fonts.h"
#if CONFIG_FILM_UI_INK
#include "ui_bg.h"          /* ui_bg_menu：与主菜单同款彩底（纸板 / 白卡套 / 黄卡活区） */
#include "ui_assets.h"      /* UI_ICON_GB：Ink 手绘掌机图标 160x160 */
#include "ui_display.h"     /* ui_display_bg_begin / commit / clear */
#endif

/* 关掉 peanut-GB 的高精度 LCD 模拟（默认 1）：它按 dot 级模拟 STAT/LY 时序，
 * 对依赖该时序的滚动特效更准，但实测拖慢 2~4 倍，而本设备只有 5Hz 的屏，
 * 精度换帧率不划算。副作用：dmg-acid2 这类极严格 PPU 测试会有一两项不通过，
 * 常规游戏不受影响。 */
#define PEANUT_GB_HIGH_LCD_ACCURACY 0

#include "peanut_gb.h"   /* 单头文件库：本 .c 是唯一实现单元（未定义 HEADER_ONLY） */

/*********************************************************************
 * MACROS
 */
#define GB_TAG              "app_gb"

#define GB_DIR              "/sdcard/gb"
#define GB_MAX_ROMS         (48)
#define GB_ROM_NAME_MAX     (64)   /* 单条文件名上限，同时决定 m_roms 的静态占用（48×64B） */
/* 单 ROM 上限由 PSRAM 容量决定，不是 flash：整份 ROM 进 PSRAM，再叠约 97KB
 * 模拟器缓冲。n16r8（8MB Octal）给 4MB，n4r2（2MB Quad）给 1.5MB，
 * 否则大 ROM 会先过大小检查、再在 malloc 上失败（错误信息也不如"ROM 太大"清楚）。 */
#define GB_ROM_BYTES_MAX    ((size_t)CONFIG_ARK_GB_ROM_MAX_KB * 1024u)

#define GB_LCD_W            (160)
#define GB_LCD_H            (144)
#define GB_LCD_BYTES        (GB_LCD_W * GB_LCD_H)
#define GB_MONO_BYTES       (EPD_WIDTH * EPD_HEIGHT / 8)

#define GB_SCALE            (3)
#define GB_FRAME_W          (GB_LCD_W * GB_SCALE)   /* 480 */
#define GB_FRAME_H          (GB_LCD_H * GB_SCALE)   /* 432 */
#define GB_OX               ((EPD_WIDTH  - GB_FRAME_W) / 2)  /* 120 */
#define GB_OY               ((EPD_HEIGHT - GB_FRAME_H) / 2)  /* 24  */

#define GB_CART_RAM_SIZE    (32 * 1024)

/* ---- 列表页版式 ----
 * 正文区 = 屏宽 − 2×安全边距（440），高度见 app_shell.h 的 SHELL_BODY_TOP/BOTTOM
 * （逻辑竖屏 480×720 → 正文 636）。数值与主菜单同一套留白节奏，故不写满整屏。 */
#define GB_PG_W             (UI_LOGICAL_W - 2 * SHELL_BODY_PAD_X)   /* 440 */

#define GB_PG_HEADER_H      (22)     /* 表头行：标签 + 弹性横线 + 序号 */
#define GB_PG_RULE1_Y       (26)     /* 表头下的通栏横线 */
#define GB_PG_LIST_Y        (34)     /* 列表起点 */
#define GB_PG_ROW_H         (44)
#define GB_PG_ROWS          (8)      /* 8×44 = 352 → 列表到 386 */
#define GB_PG_RULE2_Y       (398)    /* 列表与选中详情之间的横线 */
#define GB_PG_ACTIVE_Y      (408)    /* "当前"标签 + 完整文件名 */
#define GB_PG_ACTIVE_H      (40)
#define GB_PG_PANEL_Y       (456)    /* 操作说明面板（四行，含手柄退出组合键） */
#define GB_PG_PANEL_H       (124)
#define GB_PG_PANEL_LINE_H  (25)     /* 面板内行距 */
#define GB_PG_NOTICE_Y      (580)    /* 启动失败提示（默认隐藏） */
#define GB_PG_NOTICE_H      (34)

/* 行内序号用 lv_font_unscii_16：注意它的 adv_w 是 256/16 = **16px 一个字**，
 * 不是常见点阵的 8px。两位序号占 32px，故文件名要退到 12+32+12=56，
 * 早期写 40 会让"01"和文件名重叠 4px（看起来粘在一起）。 */
#define GB_PG_ROM_NUM_X     (12)     /* 行内序号左边界 */
#define GB_PG_ROM_NUM_W     (32)     /* 两位序号实际宽度（unscii_16 每字 16px） */
#define GB_PG_ROM_NAME_X    (56)     /* 行内文件名 = NUM_X + NUM_W + 12 */

#if CONFIG_FILM_UI_INK
/* ---- Ink 列表页版式（黄卡局部坐标 432×588，与设计稿 .output/ink-gb/mock.py 对齐） ----
 * 假彩色双层同主菜单：彩底固定为 ui_bg_menu（纸板底 / 白卡套 / 黄卡），
 * 一切会变的内容都落在黄卡里；卡外只有与其它 Ink 页一致的静态墨迹。 */
#define GB_INK_CARD_X           (24)
#define GB_INK_CARD_Y           (76)
#define GB_INK_CARD_W           (432)
#define GB_INK_CARD_H           (588)

#define GB_INK_ROWS             (7)      /* 7×36 = 252 → 列表到 y=476 */
#define GB_INK_ROW_X            (22)
#define GB_INK_ROW_W            (388)
#define GB_INK_ROW_H            (34)
#define GB_INK_ROW_PITCH        (36)
#define GB_INK_LIST_Y           (226)
#define GB_INK_NUM_X            (12)     /* 行内序号左边界（ui_font_18） */
#define GB_INK_NAME_X           (48)     /* 行内文件名缩进（序号 2 位 + 间距） */
#define GB_INK_SEP_X            (8)      /* 行间细分隔线内缩 */
#define GB_INK_SEP_W            (372)

#define GB_INK_PERF_Y           (214)    /* 表头下齿孔虚线 */
#define GB_INK_RULE_Y           (484)    /* 列表下通栏实线 */
#define GB_INK_DETAIL_Y         (494)
#define GB_INK_DETAIL_H         (26)
#define GB_INK_DETAIL_TAG_W     (64)     /* 「当前 / ACTIVE」「提示 / 失败」黑药丸宽 */
#define GB_INK_DETAIL_NAME_X    (72)     /* 药丸 64 + 间距 8 */
#define GB_INK_DETAIL_NAME_W    (316)    /* 388 - 72 */

#define GB_INK_HINTS_Y          (532)    /* 底部两行手柄提示（18px × 2） */
#define GB_INK_NOTICE_Y         (539)    /* 底部提示条（默认隐藏，占提示区） */
#define GB_INK_NOTICE_H         (24)
#define GB_INK_EMPTY_Y          (272)    /* 空目录面板（圆角描边） */
#define GB_INK_EMPTY_H          (120)

#define GB_INK_ICON_X           (248)    /* 160×160 掌机图标 1:1，不缩放 */
#define GB_INK_ICON_Y           (40)
#define GB_INK_ICON_SCALE       (256)
#endif

/* 手柄断流判定：超时即视为全部松开，避免"卡键"。
 * 必须明显大于 ForFilm 的按住重发包周期（js/gamepad.js 的 GP_KEEPALIVE_MS = 400ms），
 * 否则按住不动时会因为两包之间刚好 400ms 而周期性掉键。松开时会立刻发 0x0000，
 * 所以这里放宽不影响"抬手即停"的响应。 */
#define GB_PAD_STALE_MS     (1000u)

/* 列表页用手柄上下滚动的自动重复：首次长按 600ms 后每 200ms 走一格 */
#define GB_NAV_DELAY_MS     (600u)
#define GB_NAV_REPEAT_MS    (200u)
#define GB_NAV_TICK_MS      (100u)   /* 页面里轮询手机的周期（与旧版 app tick 同节拍） */
/* 从游戏回到列表后的手柄冷却：游戏期间按下的 A/START 边沿可能还留在服务层，
 * 冷却期内先丢弃，免得一退出就又被"确认"了一次、立刻重新开始游戏。 */
#define GB_PAD_REARM_US     (600000)

/* 手机手柄退出游戏：L+R 同时按住这么久才生效。
 * GB 原生卡带没有 L/R 键（DMG 只有 A/B/START/SELECT/十字），peanut-GB 也不把这两位
 * 映射进 joypad，所以它们在游戏里完全空闲——拿来当退出组合，任何游戏都碰不到。
 * 用"长按"而不是"同按即退"，是因为手机上双指同按本来就少见，再加 600ms 门槛，
 * 基本不会误触把进度按没了。 */
#define GB_EXIT_HOLD_MS     (600u)

/* ---- 帧节奏 ----
 * GB 一帧 = 70224 时钟 / 4194304Hz ≈ 16743us（59.73Hz）。
 *
 * 早期版本靠 app_manager 的 100ms tick 驱动（每次补齐欠帧再刷屏），实测有三个问题：
 *   1) tick 周期 100ms 白等一轮 + 刷屏阻塞 197ms ⇒ 画面只有 3Hz 出头；
 *   2) 按键靠 tick 采样，短于 100ms 的轻点直接被跳过（"按了不走"）；
 *   3) 按键要等下一轮才生效，操作延迟感 300ms 量级。
 * 现在改成 app 自己起一个运行任务：按 16.74ms 节拍跑帧，到刷屏点才上屏，
 * 中间不空等。游戏逻辑仍按真实时间对齐（落后补帧、落后太多才丢帧）。
 */
#define GB_FRAME_US         (16743)
#define GB_CATCHUP_MAX_FR   (20u)     /* 落后超过这么多帧就把欠账丢掉，避免长时间阻塞后暴追 */

/* 两次上屏的最小间隔（从发起一帧算起）。
 * mono 刷新走异步接口：hal_epd_display_mono_start 推完 SPI（约 36ms）发完 REF
 * 就返回，面板后续约 150ms 的 BUSY 等待与模拟重叠，下次提交前
 * hal_epd_display_mono_wait 补等收尾。面板一帧周期约 197ms，这里取 190ms：
 * 到点时 BUSY 通常已释放（立即返回），偶有未结束也只补等剩下几 ms，
 * 上屏频率贴近面板上限（约 5Hz），而游戏时间不再被刷屏挤掉（接近满速）。 */
#define GB_DISPLAY_MIN_US   (190000)
#define GB_SIM_STACK        (8192)
#define GB_SIM_PRIO         (5)

/* 手柄短按至少要"保持"这么多帧，否则 16.74ms 一帧的模拟会看不到 30~50ms 的轻点 */
#define GB_PAD_HOLD_FRAMES  (4)

#define GB_STAT_MS          (3000u)   /* 性能日志周期 */
#define GB_FAULT_LIMIT      (400u)    /* 非法指令/非法读累计到这个数就判定 ROM 坏 */

/*********************************************************************
 * TYPEDEFS
 */
typedef struct {
    uint8_t sel;        /* 上次选中的 ROM 索引 */
    uint8_t render_mode;/* 渲染模式 APP_GB_RENDER_*（原 reserved 字节：旧固件恒 0=二值化，
                           复用后旧存档无需失效，选中的 ROM 下标也不会丢） */
} gb_state_t;

/* 下行列表快照（APP_UI_MSG_GB_LIST 的负载）。同一个 MCU 内两次拷贝，
 * 字节序一致，故直接用 uint16_t 而不做字节序转换。 */
typedef struct {
    uint16_t sel;
    uint16_t count;
} gb_list_msg_t;

/* 列表页的一行控件（页内常驻，刷新时只改文字与配色） */
typedef struct {
    lv_obj_t *row;    /* 行容器（选中时整行反色） */
    lv_obj_t *num;    /* 行首序号 */
    lv_obj_t *name;   /* 文件名 */
    lv_obj_t *sep;    /* 行尾分隔线（选中行反色时隐藏） */
} gb_row_t;

#if CONFIG_FILM_UI_INK
/* Ink 行控件：选中行是圆角黑胶囊，序号用 18px 墨体数字，文件名用用户文本字库 */
typedef struct {
    lv_obj_t *row;
    lv_obj_t *num;
    lv_obj_t *name;
    lv_obj_t *sep;
} gb_ink_row_t;
#endif

/*********************************************************************
 * LOCAL VARIABLES
 */
static struct gb_s m_gb;               /* 内部 RAM：高频访问 */

static uint8_t *m_lcd = NULL;          /* PSRAM：160×144，值 0..3 */
static uint8_t *m_mono = NULL;         /* PSRAM：720×480 1bpp 送屏 */
static uint8_t *m_cram = NULL;         /* PSRAM：卡带 RAM */
static int16_t *m_derr = NULL;         /* 内部 RAM（不够退回 PSRAM）：Atkinson 3 行误差缓冲 */

static uint8_t *m_rom = NULL;          /* PSRAM：当前 ROM */
static uint32_t m_rom_size = 0;

/* ROM 名表：只在 app 任务侧写（扫描），页面侧读。写入只发生在页面主动
 * 请求同步的那一回合，队列往返构成内存屏障，故无需额外的锁。 */
static char     m_roms[GB_MAX_ROMS][GB_ROM_NAME_MAX];
static uint16_t m_rom_count = 0;

static const char *m_err = NULL;   /* 最近一次启动失败的原因（已按语言选好的静态串） */
static char        m_err_msg[40];  /* 带数字的失败原因（ROM 上限），m_err 指向它 */

static uint16_t m_sel = 0;         /* app 任务侧的选中索引（页面选谁就是谁，用于落盘） */
static uint8_t  m_session = 0;

/* 页面是否处于"游戏占屏"状态：页面读它来决定按键/手柄是否还归列表用 */
static volatile uint8_t m_playing = 0;

/* 游戏内手柄：把"按下过"的键锁存若干帧，避免按帧采样漏掉短促轻点 */
static uint16_t m_pad_latch = 0;
static uint8_t  m_pad_latch_frames = 0;

/* 上一帧的 joypad 位图（0 = 按下），用来找"按下沿"去请求手柄中断。
 * 0x00 是"全按下"，所以起始值不会凭空造出一个边沿。 */
static uint8_t  m_joyp_prev = 0x00;

/* 手柄界面的「退出游戏」键（0x75 bit10）：读到边沿就置位，由模拟任务消费 */
static volatile uint8_t m_pad_exit_req = 0;

/* 运行任务（模拟 + 到点上屏），只在游戏进行期间存在 */
static TaskHandle_t  m_sim_task = NULL;
static volatile bool m_sim_stop = false;
static volatile bool m_sim_selfstop = false;  /* 故障自停：收尾由任务自己做 */
static int64_t       m_next_frame_us = 0;     /* 下一帧的目标时刻 */
static int64_t       m_last_disp_us  = 0;     /* 上一次上屏的时刻 */

/* 非法指令/非法读计数：连续增长说明 ROM 或卡带映射有问题 */
static uint32_t m_fault_count = 0;

/* L+R 长按退出的计时起点（0 = 当前没按着；只在模拟任务里读写） */
static int64_t m_exit_hold_us = 0;

/* 帧节奏与性能统计 */
static int64_t  m_stat_t0 = 0;      /* 统计窗口起点 */
static uint32_t m_stat_frames = 0;  /* 窗口内模拟的游戏帧数 */
static uint32_t m_stat_rounds = 0;  /* 窗口内刷屏次数 */
static uint64_t m_stat_emu_us = 0;  /* 窗口内纯模拟耗时 */
static uint64_t m_stat_blit_us = 0; /* 窗口内二值化耗时 */
static uint64_t m_stat_disp_us = 0; /* 窗口内刷屏耗时 */
static uint32_t m_stat_waits = 0;   /* 窗口内"HALT 等外部事件"的早退次数（日志诊断用） */

/* ---- 页面侧（全部只在 ui_task 上下文访问） ---- */
static app_shell_t m_shell;
static lv_obj_t *m_pg_active_name = NULL;
static lv_obj_t *m_pg_counter = NULL;
static lv_obj_t *m_pg_empty_hint = NULL;
static lv_obj_t *m_pg_notice_row = NULL;
static lv_obj_t *m_pg_notice_tag = NULL;    /* 提示条的「提示 / 失败」标签 */
static lv_obj_t *m_pg_notice_text = NULL;
static gb_row_t  m_pg_rows[GB_PG_ROWS];
static lv_timer_t *m_pg_pad_timer = NULL;
static uint16_t m_pg_sel = 0;
static uint16_t m_pg_nav_acc = 0;
static uint8_t  m_pg_nav_repeating = 0;
static uint8_t  m_pg_was_playing = 0;      /* 上一拍是否在游戏里（用于识别回到列表的那一刻） */
static int64_t  m_pg_pad_arm_us = 0;       /* 早于这个时刻的手柄事件一律丢弃（冷却期） */

#if CONFIG_FILM_UI_INK
/* Ink 页面控件（全部在黄卡活区内，除卡外静态墨迹外不碰彩印区） */
static lv_obj_t *m_ink_counter = NULL;         /* 右上「01 / 07」 */
static lv_obj_t *m_ink_icon = NULL;            /* 160×160 掌机图标 */
static lv_obj_t *m_ink_empty = NULL;           /* 空目录面板（默认隐藏） */
static lv_obj_t *m_ink_detail = NULL;          /* 「当前」行（空目录时隐藏） */
static lv_obj_t *m_ink_detail_name = NULL;
static lv_obj_t *m_ink_hints = NULL;           /* 底部手柄提示（提示条出现时让位） */
static lv_obj_t *m_ink_notice = NULL;          /* 底部提示条（默认隐藏） */
static lv_obj_t *m_ink_notice_tag = NULL;
static lv_obj_t *m_ink_notice_text = NULL;
static gb_ink_row_t m_ink_rows[GB_INK_ROWS];
static uint8_t m_ink_theme_live = 0;           /* 彩底是否申请成功（失败退化为纯 mono 页） */
static uint8_t m_ink_notice_on = 0;            /* 提示条正显示（压住手柄提示） */
#endif

static const gb_state_t GB_STATE_DEFAULT = {0, APP_GB_RENDER_BINARY};
static gb_state_t m_state = {0, APP_GB_RENDER_BINARY};

/*********************************************************************
 * LOCAL FUNCTIONS
 */
static const char *app_gb_enter_block_reason(void);
static bool app_gb_on_back(void);
static bool app_gb_on_double(void);

static bool gb_alloc_buffers(void);
static void gb_free_buffers(void);
static void gb_scan_roms(void);
static bool gb_load_rom(uint16_t idx);
static void gb_free_rom(void);
static bool gb_start_game(uint16_t idx);
static void gb_stop_game(void);
static void gb_sim_task(void *arg);
static void gb_build_mono(void);
static void gb_build_mono_binary(void);
static void gb_build_mono_coarse(void);
static void gb_build_mono_fine(void);
static void gb_expand_init(void);
static void gb_param_set(const uint8_t *tlv, uint8_t len);
static uint8_t gb_param_get(uint8_t *out, uint8_t max);
static uint8_t gb_read_joypad(void);
static void gb_report_error(void);

/*********************************************************************
 * 缓冲分配（PSRAM）
 */
static bool gb_alloc_buffers(void)
{
    /* 细网点：3 行 × (GB_FRAME_W + 1) 个 int16（每行前后各多 1 个槽位做哨兵） */
    const size_t derr_bytes = (size_t)(GB_FRAME_W + 1) * 3 * sizeof(int16_t);
    if(m_mono == NULL) m_mono = heap_caps_malloc(GB_MONO_BYTES, MALLOC_CAP_SPIRAM);
    if(m_lcd  == NULL) m_lcd  = heap_caps_malloc(GB_LCD_BYTES,  MALLOC_CAP_SPIRAM);
    if(m_cram == NULL) m_cram = heap_caps_calloc(1, GB_CART_RAM_SIZE, MALLOC_CAP_SPIRAM);
    if(m_derr == NULL)
    {
        /* 误差行逐像素读写，放内部 RAM 远快于 PSRAM；内部 RAM 不够再退回 PSRAM */
        m_derr = heap_caps_malloc(derr_bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        const bool in_psram = (m_derr == NULL);
        if(in_psram) m_derr = heap_caps_malloc(derr_bytes, MALLOC_CAP_SPIRAM);
        if(m_derr != NULL)
            sys_logi(GB_TAG, "err rows %uB in %s", (unsigned)derr_bytes,
                     in_psram ? "psram" : "internal");
    }

    if(m_mono == NULL || m_lcd == NULL || m_cram == NULL || m_derr == NULL)
    {
        sys_loge(GB_TAG, "psram alloc failed (mono=%p lcd=%p cram=%p derr=%p)",
                 m_mono, m_lcd, m_cram, m_derr);
        gb_free_buffers();
        return false;
    }
    return true;
}

static void gb_free_buffers(void)
{
    if(m_mono) { heap_caps_free(m_mono); m_mono = NULL; }
    if(m_lcd)  { heap_caps_free(m_lcd);  m_lcd  = NULL; }
    if(m_cram) { heap_caps_free(m_cram); m_cram = NULL; }
    if(m_derr) { heap_caps_free(m_derr); m_derr = NULL; }
}

/* 横向 3 倍放大查表：输入 8 个 GB 像素的位图（bit7 最左），输出 24 bit = 3 字节。
 * 二值化与「先抖动后放大」两档都用它把 160 像素宽的行摊成 480 像素。 */
static uint8_t m_expand[256][3];

static void gb_expand_init(void)
{
    for(int v = 0; v < 256; v++)
    {
        uint32_t out = 0;
        for(int i = 0; i < 8; i++)
        {
            if(v & (0x80 >> i)) out |= 0x7u << (21 - i * 3);
        }
        m_expand[v][0] = (uint8_t)((out >> 16) & 0xFF);
        m_expand[v][1] = (uint8_t)((out >>  8) & 0xFF);
        m_expand[v][2] = (uint8_t)( out        & 0xFF);
    }
}

/*********************************************************************
 * peanut-GB 回调
 */
static uint8_t gb_rom_read_cb(struct gb_s *gb, const uint_fast32_t addr)
{
    (void)gb;
    if(m_rom != NULL && addr < m_rom_size) return m_rom[addr];
    return 0xFF;
}

static uint8_t gb_cart_ram_read_cb(struct gb_s *gb, const uint_fast32_t addr)
{
    (void)gb;
    if(m_cram != NULL && addr < GB_CART_RAM_SIZE) return m_cram[addr];
    return 0xFF;
}

static void gb_cart_ram_write_cb(struct gb_s *gb, const uint_fast32_t addr, const uint8_t val)
{
    (void)gb;
    if(m_cram != NULL && addr < GB_CART_RAM_SIZE) m_cram[addr] = val;
}

static void gb_error_cb(struct gb_s *gb, const enum gb_error_e err, const uint16_t addr)
{
    (void)gb;

    /* 损坏的 ROM 会让这两个错误每帧刷几十条，日志自身就能把串口和 CPU 拖死。
     * 前 8 条照打（够定位问题），之后静默，只保留计数。 */
    if(m_fault_count < 8u)
    {
        sys_logw(GB_TAG, "gb fault %d @0x%04X", (int)err, (unsigned)addr);
    }
    else if(m_fault_count == 8u)
    {
        sys_logw(GB_TAG, "gb fault keeps firing, further lines suppressed");
    }
    if(m_fault_count != 0xFFFFFFFFu) m_fault_count++;
}

static void gb_lcd_draw_line_cb(struct gb_s *gb, const uint8_t *pixels, const uint_fast8_t line)
{
    (void)gb;
    if(m_lcd == NULL || line >= GB_LCD_H) return;
    uint8_t *dst = m_lcd + (size_t)line * GB_LCD_W;
    for(int x = 0; x < GB_LCD_W; x++) dst[x] = (uint8_t)(pixels[x] & 0x03);
}

/*********************************************************************
 * ROM 目录与加载
 */
static void gb_scan_roms(void)
{
    m_rom_count = 0;
    DIR *dir = opendir(GB_DIR);
    if(dir == NULL)
    {
        sys_logw(GB_TAG, "open %s failed", GB_DIR);
        return;
    }

    struct dirent *entry;
    while((entry = readdir(dir)) != NULL && m_rom_count < GB_MAX_ROMS)
    {
        const char *name = entry->d_name;
        const char *ext = strrchr(name, '.');
        if(ext == NULL) continue;
        if(strcasecmp(ext, ".gb") != 0 && strcasecmp(ext, ".gbc") != 0) continue;
        /* 名字超过缓冲就先跳过：截断后的名字 fopen 一定失败，
           与其在列表里放一条永远打不开的项，不如直接不显示 */
        if(strlen(name) >= GB_ROM_NAME_MAX) continue;

        strncpy(m_roms[m_rom_count], name, GB_ROM_NAME_MAX - 1);
        m_roms[m_rom_count][GB_ROM_NAME_MAX - 1] = '\0';
        m_rom_count++;
    }
    closedir(dir);
    sys_logi(GB_TAG, "found %u rom(s) in %s", (unsigned)m_rom_count, GB_DIR);
}

static void gb_free_rom(void)
{
    if(m_rom != NULL)
    {
        heap_caps_free(m_rom);
        m_rom = NULL;
    }
    m_rom_size = 0;
}

static bool gb_load_rom(uint16_t idx)
{
    if(idx >= m_rom_count) return false;

    char path[sizeof(GB_DIR) + GB_ROM_NAME_MAX + 2];
    snprintf(path, sizeof(path), "%s/%s", GB_DIR, m_roms[idx]);

    FILE *f = fopen(path, "rb");
    if(f == NULL)
    {
        sys_logw(GB_TAG, "open %s failed", path);
        m_err = app_text("文件打不开", "OPEN FAILED");
        return false;
    }

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    /* sz 为 long，先挡掉负值（ftell 失败）再做无符号比较，免得负值被折成
     * 特大数误报成"超限"。上限按变体由 CONFIG_ARK_GB_ROM_MAX_KB 给出
     * （n4r2 1536KB / n16r8 4096KB），提示里带实际数值。 */
    if(sz <= 0 || (uint64_t)sz > (uint64_t)GB_ROM_BYTES_MAX)
    {
        sys_logw(GB_TAG, "rom size invalid: %ld (max %uKB)", sz,
                 (unsigned)CONFIG_ARK_GB_ROM_MAX_KB);
        if(sz <= 0)
        {
            m_err = app_text("文件是空的", "EMPTY ROM");
        }
        else
        {
            snprintf(m_err_msg, sizeof(m_err_msg), "%s %uKB",
                     app_text("ROM 超过", "ROM OVER"),
                     (unsigned)CONFIG_ARK_GB_ROM_MAX_KB);
            m_err = m_err_msg;
        }
        fclose(f);
        return false;
    }

    m_rom = heap_caps_malloc((size_t)sz, MALLOC_CAP_SPIRAM);
    if(m_rom == NULL)
    {
        sys_logw(GB_TAG, "rom alloc %ld failed", sz);
        m_err = app_text("内存不足，放不下这份 ROM", "NO PSRAM FOR ROM");
        fclose(f);
        return false;
    }

    size_t got = fread(m_rom, 1, (size_t)sz, f);
    fclose(f);
    if(got != (size_t)sz)
    {
        sys_logw(GB_TAG, "rom read %u/%ld", (unsigned)got, sz);
        m_err = app_text("ROM 读取失败", "ROM READ FAILED");
        gb_free_rom();
        return false;
    }

    m_rom_size = (uint32_t)sz;
    return true;
}

/*********************************************************************
 * 手柄
 */

/**
 * @brief 取本帧的手柄位图：当前按住 的键 + 最近按下过 的键（锁存若干帧）
 *
 * 模拟一帧只有 16.74ms，而手机上轻点一下可能只有 30~50ms。若只在帧边界
 * 读一次状态，很容易整段按下落在两次采样之间（按了等于没按，表现就是
 * "一下走不了一格"）。所以把 BLE 写入端的 0→1 边沿锁存下来，强制保持
 * GB_PAD_HOLD_FRAMES 帧，保证游戏至少看到一次完整的按下→松开。
 */
static uint16_t gb_pad_bits(void)
{
    uint16_t p = 0;

    if(service_gamepad_is_live(GB_PAD_STALE_MS))
    {
        p = service_gamepad_get();

        uint16_t pressed = service_gamepad_take_pressed();

        /* 「退出游戏」不是 GB 键：单独提到标志位，交给模拟任务收尾，
           不参与下面的 hold 锁存（否则它会被当成一个"按住的键"留在位图里）。 */
        if(pressed & SERVICE_GAMEPAD_EXIT)
        {
            m_pad_exit_req = 1;
            pressed &= (uint16_t)~SERVICE_GAMEPAD_EXIT;
        }

        if(pressed != 0)
        {
            m_pad_latch |= pressed;
            m_pad_latch_frames = GB_PAD_HOLD_FRAMES;
        }
    }

    if(m_pad_latch_frames != 0)
    {
        p |= m_pad_latch;
        if(--m_pad_latch_frames == 0) m_pad_latch = 0;
    }

    return (uint16_t)(p & (uint16_t)~SERVICE_GAMEPAD_EXIT);
}

static uint8_t gb_read_joypad(void)
{
    uint8_t jp = 0xFF;   /* 0 = 按下 */
    uint16_t p = gb_pad_bits();

    if(p & SERVICE_GAMEPAD_A)      jp &= (uint8_t)~JOYPAD_A;
    if(p & SERVICE_GAMEPAD_B)      jp &= (uint8_t)~JOYPAD_B;
    if(p & SERVICE_GAMEPAD_SELECT) jp &= (uint8_t)~JOYPAD_SELECT;
    if(p & SERVICE_GAMEPAD_START)  jp &= (uint8_t)~JOYPAD_START;
    if(p & SERVICE_GAMEPAD_UP)     jp &= (uint8_t)~JOYPAD_UP;
    if(p & SERVICE_GAMEPAD_DOWN)   jp &= (uint8_t)~JOYPAD_DOWN;
    if(p & SERVICE_GAMEPAD_LEFT)   jp &= (uint8_t)~JOYPAD_LEFT;
    if(p & SERVICE_GAMEPAD_RIGHT)  jp &= (uint8_t)~JOYPAD_RIGHT;

    /* [手柄中断] 真机在按键线被拉低（位 1→0）时请求 INT 0x60。peanut-GB 只做
     * 轮询、从不产生这个中断，于是"halt 等按键"的 ROM（snake 的标题页就是）
     * 会停在 halt 上再也醒不过来。这里在按下沿补一次请求；只有游戏自己把
     * IE 的 bit4 打开时才会真的进中断，其它 ROM 照旧靠轮询读 P1。 */
    if((uint8_t)(m_joyp_prev & (uint8_t)~jp) != 0)
    {
        m_gb.hram_io[IO_IF] |= CONTROL_INTR;
    }
    m_joyp_prev = jp;

    return jp;
}

/*********************************************************************
 * 游戏流程
 */

/**
 * @brief 把启动失败的原因投给页面（app 任务 → ui_task）
 *
 * 页面已因 ui_core_pause() 暂停时，这条消息会和随后的 resume 一起排队：
 * 先落提示，再整屏重绘，用户看到的是"列表页 + 底部提示条"。
 */
static void gb_report_error(void)
{
    const char *why = (m_err != NULL) ? m_err : app_text("未知错误", "UNKNOWN");
    (void)ui_core_post(APP_UI_MSG_GB_ERR, why, (uint8_t)strlen(why));
}

/**
 * @brief 启动选中的 ROM，并把面板从 UI 层接过来
 *
 * 顺序很重要：先把 ROM 读进来、把卡带校验做完，全部通过之后才
 * ui_core_pause() —— 否则一份坏 ROM 也会白付一次整屏清场（约 3s）的代价。
 */
static bool gb_start_game(uint16_t idx)
{
    if(m_playing) return true;   /* 已经在跑（连按两下确认）：不重复接管面板 */

    /* 游戏运行期间屏蔽自动休眠：手柄输入走 BLE 0x75，不会重置 monitor 的空闲计时，
       否则玩到一半会被自动休眠打断（手动长按依旧可以睡，睡后回休眠卡）。 */
    service_monitor_set_auto_sleep_inhibit(true);

    m_err = NULL;
    if(!gb_alloc_buffers())
    {
        service_monitor_set_auto_sleep_inhibit(false);
        m_err = app_text("内存不足", "OUT OF MEMORY");
        return false;
    }

    gb_free_rom();
    if(!gb_load_rom(idx))
    {
        service_monitor_set_auto_sleep_inhibit(false);
        return false;   /* gb_load_rom 已写好 m_err */
    }

    /* CGB-only 卡带（0x143 == 0xC0）在 DMG 内核上跑不了：peanut-GB 不模拟 CGB，
       进去只会花屏/黑屏。这里提前拒掉并说明原因，省得用户对着乱码猜。 */
    if(m_rom_size > 0x143 && m_rom[0x143] == 0xC0)
    {
        sys_logw(GB_TAG, "CGB-only rom unsupported: %s", m_roms[idx]);
        gb_free_rom();
        service_monitor_set_auto_sleep_inhibit(false);
        m_err = app_text("这个 ROM 只支持 GBC", "CGB ONLY ROM");
        return false;
    }

    memset(m_cram, 0, GB_CART_RAM_SIZE);
    memset(m_lcd,  0, GB_LCD_BYTES);

    enum gb_init_error_e rc = gb_init(&m_gb, gb_rom_read_cb, gb_cart_ram_read_cb,
                                      gb_cart_ram_write_cb, gb_error_cb, NULL);
    if(rc != GB_INIT_NO_ERROR)
    {
        sys_logw(GB_TAG, "gb_init failed rc=%d rom=%s", (int)rc, m_roms[idx]);
        service_monitor_set_auto_sleep_inhibit(false);
        m_err = (rc == GB_INIT_CARTRIDGE_UNSUPPORTED)
                    ? app_text("不支持这种卡带", "UNSUPPORTED CARTRIDGE")
                    : app_text("ROM 校验失败", "BAD ROM CHECKSUM");
        gb_free_rom();
        return false;
    }

    /* 校验全过：现在才把面板要过来。ui_core_pause() 会关掉 UI 输出闸门、
       结束 UI 的 mono 会话，并等 ui_task 确认"此刻起没有 flush 在飞行"，
       之后才轮到直绘，避免两个任务同时推 SPI。 */
    ui_core_pause();

    /* 列表页刚在屏上，快刷波形没有彻底擦除的相位，直接叠游戏画面会留下
       反色行/横线的残影。硬复位一下，让下面这一帧先走完整清场（约 3s，
       与"从主菜单切进直绘 app"付的是同一笔代价）。 */
    app_render_clean_panel();

    m_gb.display.lcd_draw_line = gb_lcd_draw_line_cb;
    m_gb.direct.joypad = 0xFF;

    /* 连续帧用 mono 会话：省掉每帧约 100ms 的 PON/POF，差分快刷冲 5Hz */
    if(!m_session)
    {
        hal_epd_mono_session_begin();
        m_session = 1;
    }

    /* 首帧：建 3× 放大表 + 跑一帧 + 上屏，让进游戏立刻看到画面 */
    gb_expand_init();
    memset(m_mono, 0x00, GB_MONO_BYTES);   /* 擦掉列表页残留：gb_build_mono 只写中间 480×432 */
    m_joyp_prev = 0x00;                    /* 新游戏：不吃上一局遗留的"按下沿" */
    m_gb.direct.joypad = gb_read_joypad();
    gb_run_frame(&m_gb);
    gb_build_mono();
    app_render_display_mono(m_mono);

    /* 运行任务：从这里接手，按 16.74ms 节拍推进，到点才刷屏 */
    m_fault_count      = 0;
    m_pad_latch        = 0;
    m_pad_latch_frames = 0;
    m_pad_exit_req     = 0;
    m_exit_hold_us     = 0;
    m_sim_stop         = false;
    m_sim_selfstop     = false;
    m_last_disp_us     = esp_timer_get_time();
    m_next_frame_us    = m_last_disp_us + (int64_t)GB_FRAME_US;

    m_stat_t0      = m_last_disp_us;
    m_stat_frames  = 0;
    m_stat_rounds  = 0;
    m_stat_emu_us  = 0;
    m_stat_blit_us = 0;
    m_stat_disp_us = 0;
    m_stat_waits   = 0;

    if(xTaskCreate(gb_sim_task, "gb_sim", GB_SIM_STACK, NULL, GB_SIM_PRIO, &m_sim_task) != pdPASS)
    {
        sys_loge(GB_TAG, "no memory for sim task");
        m_err = app_text("内存不足，起不了模拟任务", "OUT OF MEMORY");
        m_sim_task = NULL;
        hal_epd_mono_session_end();
        m_session = 0;
        gb_free_rom();
        ui_core_resume();
        service_monitor_set_auto_sleep_inhibit(false);
        return false;
    }

    m_sel  = idx;
    m_state.sel = (uint8_t)(idx < 255 ? idx : 254);
    m_playing = 1;

    sys_logi(GB_TAG, "start rom[%u] %s (%u bytes)", (unsigned)idx, m_roms[idx], (unsigned)m_rom_size);
    return true;
}

/**
 * @brief 停掉运行任务并释放面板（不负责恢复 UI 输出，由调用方决定）
 */
static void gb_stop_game(void)
{
    /* 先让运行任务收尾：它可能正卡在刷屏里（近 200ms），等它自己退出。
       不能直接 vTaskDelete——那样面板会停在半途，mono 会话也收不干净。 */
    if(m_sim_task != NULL)
    {
        m_sim_stop = true;

        for(int i = 0; i < 80 && m_sim_task != NULL; i++)
        {
            vTaskDelay(pdMS_TO_TICKS(10));   /* 最多等 800ms */
        }

        if(m_sim_task != NULL)
        {
            /* 任务没能自己退出（例如一直阻塞在面板 BUSY）：强删并复位面板 */
            sys_logw(GB_TAG, "sim task did not exit, forcing delete");
            vTaskDelete(m_sim_task);
            m_sim_task = NULL;
            app_render_clean_panel();
        }
    }

    if(m_session)
    {
        hal_epd_mono_session_end();
        m_session = 0;
    }
    gb_free_rom();
    m_playing = 0;
    service_monitor_set_auto_sleep_inhibit(false);
}

/**
 * @brief 运行任务：按 16.74ms 节拍推进模拟，到刷屏点才绘制并上屏
 *
 * 早先用 app_manager 的 100ms tick 驱动，每轮都白等一个 tick，再加刷屏阻塞，
 * 画面只有 3Hz 出头，按键也要等下一轮才生效。改成自带节拍后：
 *   - 刷屏走异步 mono 接口（start/wait）：发完 REF 就返回，面板 BUSY 期间继续
 *     跑模拟，下次提交前再补等；画面贴近面板上限（约 5Hz），游戏接近满速；
 *   - 每帧读一次手柄，按键采样间隔降到 16.74ms；
 *   - 只有要上屏的那一帧才做逐行绘制（其余帧 lcd_draw_line = NULL，
 *     __gb_draw_line 直接 return，省掉背景/精灵合成）。
 *
 * 自停（ROM 故障，或用户按了手柄的「退出游戏」/ L+R）时，本任务自己收尾并主动恢复
 * UI：UI 层 app 没有 on_tick，没人会来替它善后。
 */
static void gb_sim_task(void *arg)
{
    (void)arg;

    while(!m_sim_stop)
    {
        const int64_t now = esp_timer_get_time();

        /* 退游戏有两条路：手柄界面上的「退出游戏」键（0x75 bit10，点一下即退），
         * 和 L+R 同按 600ms 的备用组合（GB 原生卡带没有 L/R 键，碰不到游戏输入）。
         * 都放在节拍判断之前：等帧的空转期也在采样，松开能立刻清零。 */
        if(m_pad_exit_req)
        {
            m_pad_exit_req = 0;
            sys_logi(GB_TAG, "pad exit key, leaving game");
            m_sim_selfstop = true;
            break;
        }

        if(service_gamepad_is_live(GB_PAD_STALE_MS) &&
           (service_gamepad_get() & (uint16_t)(SERVICE_GAMEPAD_L | SERVICE_GAMEPAD_R)) ==
               (uint16_t)(SERVICE_GAMEPAD_L | SERVICE_GAMEPAD_R))
        {
            if(m_exit_hold_us == 0)
            {
                m_exit_hold_us = now;
            }
            else if(now - m_exit_hold_us >= (int64_t)GB_EXIT_HOLD_MS * 1000)
            {
                sys_logi(GB_TAG, "pad L+R held %ums, exit game", (unsigned)GB_EXIT_HOLD_MS);
                m_sim_selfstop = true;   /* 与故障自停共用收尾；m_err 为 NULL = 用户主动退出 */
                break;
            }
        }
        else
        {
            m_exit_hold_us = 0;
        }

        if(now < m_next_frame_us)
        {
            /* 还没到下一帧：必须真正阻塞让出 CPU。
             * n16r8 的 CONFIG_FREERTOS_HZ = 100（1 tick = 10ms），
             * pdMS_TO_TICKS(个位数) 会算成 0 → vTaskDelay(0) 不阻塞，
             * 任务会在这空转到满核。所以固定睡 1 tick。 */
            vTaskDelay(1);
            continue;
        }

        /* 落后超过补帧上限（例如刚从刷屏阻塞里回来，或切前台卡了一会）：
         * 直接把欠账丢掉，宁可跳帧也不要一口气追几秒。 */
        if(m_next_frame_us < now - (int64_t)GB_FRAME_US * (int64_t)GB_CATCHUP_MAX_FR)
        {
            m_next_frame_us = now;
        }

        /* 到点了：把欠的帧一次补齐，只有最后一帧绘制 */
        const bool draw = (now - m_last_disp_us >= (int64_t)GB_DISPLAY_MIN_US);
        uint32_t n = 0;

        while(n < GB_CATCHUP_MAX_FR)
        {
            const int64_t next_after = m_next_frame_us + (int64_t)GB_FRAME_US;
            const bool    last       = (next_after > now);   /* 跑完这帧就追上现在 */

            m_gb.display.lcd_draw_line = (draw && last) ? gb_lcd_draw_line_cb : NULL;
            m_gb.direct.joypad = gb_read_joypad();

            const int64_t e0 = esp_timer_get_time();
            gb_run_frame(&m_gb);
            m_stat_emu_us  += (uint64_t)(esp_timer_get_time() - e0);
            m_stat_frames++;
            if(m_gb.gb_halt) m_stat_waits++;   /* halt 让出：等按键中断 */

            m_next_frame_us = next_after;
            n++;

            if(last) break;
        }

        /* ROM 反复踩到非法指令/非法读：停下并告知，不再继续跑坏状态 */
        if(m_fault_count > GB_FAULT_LIMIT)
        {
            sys_loge(GB_TAG, "rom faulted %u times, stopping", (unsigned)m_fault_count);
            m_err = app_text("ROM 异常，文件可能已损坏", "ROM FAULT (BAD DUMP?)");
            m_sim_selfstop = true;
            break;
        }

        /* 判断"CPU 是否真的停在 HALT 等外部事件"（典型是标题页等按键中断）。
         *
         * 只看 gb_halt 是错的：绝大多数 ROM 的每帧主循环都以 EI; HALT 等 VBlank
         * 收尾（snake 每帧都这样），帧边界上 gb_halt 恒为 1，那会把整局游戏的刷屏
         * 全跳过——画面永远冻在进游戏时那一帧（按键其实生效了，只是看不到）。
         * 只有 HALT 且没有任何"已使能的待处理中断"（IF & IE == 0）时，CPU 才确实
         * 在等外部输入（手柄中断由 gb_read_joypad 的按下沿补），这时画面不会变，
         * 跳过刷屏把 197ms 让给按键采样；一旦有中断（VBlank 等）待处理就照常刷。 */
        const bool pad_wait = m_gb.gb_halt &&
                              (m_gb.hram_io[IO_IF] & m_gb.hram_io[IO_IE]) == 0;

        if(draw && !pad_wait)
        {
            const int64_t b0 = esp_timer_get_time();
            gb_build_mono();
            const int64_t b1 = esp_timer_get_time();

            /* 异步 mono：先补等上一帧的 BUSY 释放（正常已刷完，立即返回），
               再提交本帧。start 推完差分数据并发 REF 就返回，不等面板 BUSY，
               这段时间回到循环里继续跑模拟，把约 150ms 的忙等叠进模拟。 */
            const int64_t w0 = esp_timer_get_time();
            hal_epd_display_mono_wait();
            hal_epd_display_mono_start(m_mono);
            const int64_t b2 = esp_timer_get_time();

            m_stat_rounds++;
            m_stat_blit_us += (uint64_t)(b1 - b0);
            m_stat_disp_us += (uint64_t)(b2 - w0);
            m_last_disp_us  = b0;   /* 刷新周期从发起本帧算起，而非全部刷完之后 */
        }

        /* 每 3s 打一条：屏刷新率、游戏速度百分比、各阶段单片耗时（全整数运算） */
        const int64_t now2 = esp_timer_get_time();

        if(now2 - m_stat_t0 >= (int64_t)GB_STAT_MS * 1000)
        {
            uint32_t ms = (uint32_t)((now2 - m_stat_t0) / 1000);
            uint32_t r  = m_stat_rounds ? m_stat_rounds : 1;
            uint32_t f  = m_stat_frames ? m_stat_frames : 1;
            uint32_t fps_x10  = (uint32_t)((uint64_t)m_stat_rounds * 10000u / ms);
            uint32_t permille = (uint32_t)((uint64_t)m_stat_frames * GB_FRAME_US / ms);

            sys_logi(GB_TAG, "perf %ums: display %u.%uHz  game %u.%u%%  emu %uus/frame  blit %uus  disp %uus  wait %u  fault %u",
                     (unsigned)ms, (unsigned)(fps_x10 / 10), (unsigned)(fps_x10 % 10),
                     (unsigned)(permille / 10), (unsigned)(permille % 10),
                     (unsigned)(m_stat_emu_us  / f),
                     (unsigned)(m_stat_blit_us / r),
                     (unsigned)(m_stat_disp_us / r),
                     (unsigned)m_stat_waits,
                     (unsigned)m_fault_count);

            m_stat_t0      = now2;
            m_stat_frames  = 0;
            m_stat_rounds  = 0;
            m_stat_emu_us  = 0;
            m_stat_blit_us = 0;
            m_stat_disp_us = 0;
            m_stat_waits   = 0;
        }
    }

    if(m_sim_selfstop)
    {
        /* 自停：可能是 ROM 故障，也可能是用户按了手柄的「退出游戏」/ L+R。
           两者都没有外部调用者替我们收尾（UI 层 app 没有 on_tick），所以在这里
           结束会话、放掉 ROM，并把页面重绘回列表再退出。 */
        m_sim_selfstop = false;
        m_exit_hold_us = 0;
        m_pad_exit_req = 0;
        if(m_session)
        {
            hal_epd_mono_session_end();
            m_session = 0;
        }
        gb_free_rom();
        m_playing = 0;
        service_monitor_set_auto_sleep_inhibit(false);

        if(m_err != NULL)
        {
            gb_report_error();                        /* 故障：说明原因 */
        }
        else
        {
            (void)ui_core_post(APP_UI_MSG_GB_EXIT, NULL, 0);   /* 主动退出：中性提示 */
        }

        ui_core_resume();
    }

    m_sim_task = NULL;   /* 由主任务看到它变成 NULL 来判断已退出 */
    vTaskDelete(NULL);
}

/**
 * @brief 按当前渲染模式把 m_lcd（160×144, 值 0..3）转成 480×432 的 1bpp 位图
 *
 * 模式由设置页「GB 渲染」写入 m_state.render_mode（落盘，NVS）：
 *   0 二值化：四舍五入到纯黑白（shade>=2 黑），再 3× 块状放大；
 *   1 粗网点：160×144 上做 Atkinson 扩散再 3× 块状放大；
 *   2 细网点：先 3× 放大到 480×432 再逐面板像素做 Atkinson 扩散（最细腻也最费）。
 * 三种模式都只写中间 480×432；两侧留白（GB_OX）在分配时已是 0，之后不再改动。
 */
static void gb_build_mono(void)
{
    if(m_lcd == NULL || m_mono == NULL) return;

    switch(m_state.render_mode)
    {
    case APP_GB_RENDER_COARSE:
        if(m_derr != NULL) gb_build_mono_coarse();
        else gb_build_mono_binary();
        break;
    case APP_GB_RENDER_FINE:
        if(m_derr != NULL) gb_build_mono_fine();
        else gb_build_mono_binary();
        break;
    case APP_GB_RENDER_BINARY:
    default:
        gb_build_mono_binary();
        break;
    }
}

/**
 * @brief 模式 0「二值化」：160×144 阈值二值化 → 3× 块状放大
 *
 * shade 0/1 白、2/3 黑（即灰阶 170 及以上判白，与旧版阈值 128 等价）。
 * 整行 60 字节由查表一次写满，再纵向复制 3 份；不需要清行。
 */
static void gb_build_mono_binary(void)
{
    const int row_bytes = EPD_WIDTH / 8;     /* 90 */
    const int x0_byte   = GB_OX / 8;         /* 15：120 像素正好字节对齐 */
    uint8_t line[GB_FRAME_W / 8];

    for(int sy = 0; sy < GB_LCD_H; sy++)
    {
        const uint8_t *src = m_lcd + (size_t)sy * GB_LCD_W;

        /* 20 组 × 8 像素 → 60 字节 */
        for(int g = 0; g < GB_LCD_W / 8; g++)
        {
            uint8_t bits = 0;
            const uint8_t *p = src + g * 8;

            for(int b = 0; b < 8; b++)
            {
                if((p[b] & 0x03u) >= 2) bits |= (uint8_t)(0x80u >> b);
            }
            line[g * 3 + 0] = m_expand[bits][0];
            line[g * 3 + 1] = m_expand[bits][1];
            line[g * 3 + 2] = m_expand[bits][2];
        }

        /* 同一行横向放大结果纵向复制 3 份 */
        for(int s = 0; s < GB_SCALE; s++)
        {
            uint8_t *row = &m_mono[(size_t)(GB_OY + sy * GB_SCALE + s) * row_bytes + x0_byte];
            memcpy(row, line, sizeof(line));
        }
    }
}

/**
 * @brief 模式 1「粗网点」：160×144 上做 Atkinson 误差扩散，再 3× 块状放大
 *
 * 4 级灰度映射与按位扩散和「细网点」完全一致，只是先在 GB 原生分辨率上完成
 * 二值化，得到的每个 1bpp 点再摊成 3×3 块。开销约为细网点的 1/9。
 * 误差行缓冲复用 m_derr（前 3×160 个 int16），滚动方式同细网点。
 */
static void gb_build_mono_coarse(void)
{
    const int row_bytes = EPD_WIDTH / 8;     /* 90 */
    const int x0_byte   = GB_OX / 8;         /* 15 */
    const int W = GB_LCD_W;                  /* 160 */
    const int out_bytes = GB_FRAME_W / 8;    /* 60 */

    int16_t *err_cur  = m_derr;
    int16_t *err_nxt  = m_derr + W;
    int16_t *err_nxt2 = m_derr + W * 2;
    memset(m_derr, 0, (size_t)W * 3 * sizeof(int16_t));

    for(int sy = 0; sy < GB_LCD_H; sy++)
    {
        const uint8_t *src = m_lcd + (size_t)sy * GB_LCD_W;
        uint8_t bits[W / 8];                 /* 20 字节：抖动后的原生分辨率行 */
        uint8_t line[GB_FRAME_W / 8];        /* 60 字节：3× 放大后的行 */
        memset(bits, 0, sizeof(bits));

        /* 接收侧：当前像素误差 = err_cur[x] + 同行 d(x-1)+d(x-2)；
         * 下一行目标 j 收 d(j-1)+d(j)+d(j+1)，na/nb 滑窗累加后写回；下下行直写 d。 */
        int d1 = 0, d2 = 0;
        int na = 0, nb = 0;
        int16_t *out = err_nxt;
        int16_t *np2 = err_nxt2;
        uint8_t *lp  = bits;
        uint8_t  bit = 0x80u;

        for(int x = 0; x < W; x++)
        {
            const int base = 255 - (int)(src[x] & 0x03u) * 85;
            int v = base + err_cur[x] + d1 + d2;
            if(v < 0) v = 0;
            else if(v > 255) v = 255;

            const bool black = (v < 128);
            if(black) *lp |= bit;
            bit >>= 1;
            if(bit == 0) { bit = 0x80u; lp++; }

            const int d = (v - (black ? 0 : 255)) / 8;
            d2 = d1;
            d1 = d;

            const int fin = na + d;
            if(x > 0) { *out = (int16_t)(*out + fin); out++; }
            na = nb + d;
            nb = d;
            *np2++ = (int16_t)d;
        }
        err_nxt[W - 1] = (int16_t)(err_nxt[W - 1] + na);

        /* 横向 3× 查表 → 60 字节，再纵向复制 3 份 */
        for(int g = 0; g < W / 8; g++)
        {
            line[g * 3 + 0] = m_expand[bits[g]][0];
            line[g * 3 + 1] = m_expand[bits[g]][1];
            line[g * 3 + 2] = m_expand[bits[g]][2];
        }
        for(int s = 0; s < GB_SCALE; s++)
        {
            uint8_t *row = &m_mono[(size_t)(GB_OY + sy * GB_SCALE + s) * row_bytes + x0_byte];
            memcpy(row, line, out_bytes);
        }

        /* 滚动误差行：下一行 ← nxt，下下行 ← nxt2，旧当前行清空复用 */
        int16_t *tmp = err_cur;
        err_cur  = err_nxt;
        err_nxt  = err_nxt2;
        err_nxt2 = tmp;
        memset(err_nxt2, 0, (size_t)W * sizeof(int16_t));
    }
}

/**
 * @brief 模式 2「细网点」：先 3 倍放大到 480×432，再在 480×432 上做 Atkinson 扩散
 *
 * 4 级灰度按 0=白(255) 1=浅灰(170) 2=深灰(85) 3=黑(0) 映射；
 * 放大后逐像素扩散，网点细到 1 个面板像素，比粗网点更细腻、开销约 9 倍。
 * Atkinson：6 个邻居各 +1/8 残差，共扩散 3/4、丢弃 1/4，保留高反差。
 * 不刷屏，只构造位图。
 *
 * 性能：每像素 2 次顺序读 + 2 次顺序写，量化与位打包全部无分支；
 * 外层按 144 个源像素行 × 3 次重复展开，一次处理 8 个源像素拼成 3 字节；
 * 误差缓冲每行 481 个 int16 并带 1 元素偏移，去掉内层边界判断。
 */
static void gb_build_mono_fine(void)
{
    const int row_bytes = EPD_WIDTH / 8;     /* 90 */
    const int x0_byte   = GB_OX / 8;         /* 15：120 像素正好字节对齐 */
    const int stride    = GB_FRAME_W + 1;    /* 481：两端各留 1 个哨兵槽 */

    /* 3 条误差行（各 481 个 int16）：
     *   err_cur  = 上一行 3 邻居项 + 上上行隔行项（本行只读）
     *   err_nxt  = 已有上一行的隔行项，本行在其上累加 3 邻居项（下一行的输入）
     *   err_nxt2 = 本行给下下行的隔行项（整行直写） */
    int16_t *err_cur  = m_derr + 1;
    int16_t *err_nxt  = m_derr + stride + 1;
    int16_t *err_nxt2 = m_derr + stride * 2 + 1;
    memset(m_derr, 0, (size_t)stride * 3 * sizeof(int16_t));

    uint8_t *dst = &m_mono[(size_t)GB_OY * row_bytes + x0_byte];
    for(int sy = 0; sy < GB_LCD_H; sy++)
    {
        const uint8_t *src = m_lcd + (size_t)sy * GB_LCD_W;
        for(int s = 0; s < GB_SCALE; s++)
        {
            /* Atkinson 核（源像素 x,y 各给 +d）：
             *              (x+1,y) (x+2,y)
             *    (x-1,y+1) (x,y+1) (x+1,y+1)
             *              (x,y+2)
             *
             * 接收侧：当前像素 (x,y) 的误差 = err_cur[x] + 同行 d(x-1) + d(x-2)；
             * 下一行目标 j 收 d(j-1)+d(j)+d(j+1)，用 na/nb 两个寄存器滑窗，
             * 扫到源 x 时目标 x-1 的三个来源刚好齐了，读旧值加一次写回即可；
             * 下下行目标 x 只收 d(x)，直接写。
             * 每 3 个输出像素对应 1 个源像素（base 只算一次），8 组拼 3 字节。 */
            int d1 = 0, d2 = 0;     /* 同行 d(x-1)、d(x-2) */
            int na = 0, nb = 0;     /* 下一行滑窗：目标 x-1 / x 的累加值 */
            const int16_t *cp = err_cur;
            int16_t *out = err_nxt - 1;
            int16_t *np2 = err_nxt2;
            uint8_t *lp = dst;

            for(int g = 0; g < GB_LCD_W / 8; g++)
            {
                const uint8_t *sp = src + g * 8;
                uint32_t bits = 0;
                for(int j = 0; j < 8; j++)
                {
                    const int base = 255 - (int)(sp[j] & 0x03u) * 85;
                    uint32_t p3 = 0;
#define GB_FINE_PIX() do { \
                    int v = base + *cp++ + d1 + d2; \
                    if(v < 0) v = 0; else if(v > 255) v = 255; \
                    int neg = (v - 128) >> 31; \
                    p3 = (p3 << 1) | (uint32_t)(neg & 1); \
                    int d = (v - 248 + (248 & neg)) >> 3; \
                    d2 = d1; d1 = d; \
                    *out = (int16_t)(*out + na + d); out++; \
                    na = nb + d; nb = d; \
                    *np2++ = (int16_t)d; \
} while(0)
                    GB_FINE_PIX(); GB_FINE_PIX(); GB_FINE_PIX();
#undef GB_FINE_PIX
                    bits = (bits << 3) | p3;
                }
                lp[0] = (uint8_t)(bits >> 16);
                lp[1] = (uint8_t)(bits >> 8);
                lp[2] = (uint8_t)bits;
                lp += 3;
            }
            err_nxt[GB_FRAME_W - 1] = (int16_t)(err_nxt[GB_FRAME_W - 1] + na);  /* 目标 479 收尾 */
            dst += row_bytes;

            /* 滚动误差行：下一行 ← nxt，下下行 ← nxt2，旧当前行复用（整行重写） */
            int16_t *tmp = err_cur;
            err_cur  = err_nxt;
            err_nxt  = err_nxt2;
            err_nxt2 = tmp;
        }
    }
}

/*********************************************************************
 * 列表页（ui_task 上下文，独占 LVGL）
 */

/* 与主菜单同一套小工具：1-bit 面板只有黑白，颜色一律显式指定，
   不依赖主题的中间灰（I1 下中间灰会被阈值化，结果不可预期）。 */
static lv_obj_t *gb_pg_label(lv_obj_t *parent, const lv_font_t *font,
                             lv_color_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);

    lv_obj_set_style_text_font(l, font, LV_PART_MAIN);
    lv_obj_set_style_text_color(l, color, LV_PART_MAIN);
    lv_label_set_text(l, txt);
    return l;
}

/* 一块"空白盒子"：去掉全部默认样式（圆角/内边距/边框/背景），只留位置与尺寸 */
static lv_obj_t *gb_pg_box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);

    lv_obj_remove_style_all(o);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    return o;
}

/* 实心黑条：横线 / 分隔线都用它（1-bit 面板上"线"就是一行黑像素） */
static lv_obj_t *gb_pg_rule(lv_obj_t *parent, int x, int y, int w)
{
    lv_obj_t *r = gb_pg_box(parent, x, y, w, 1);

    lv_obj_set_style_bg_color(r, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_MAIN);
    return r;
}

/**
 * @brief ROM 文件名用哪套字库
 *
 * 文件名是用户自己起的，可能含中文（"魂斗罗.gb"）。正文 14/18px 子集只收录
 * 固件源码里出现过的字，盖不住任意汉字，故 n16r8 用卡包那张"用户文本"字库
 * （18px + GB2312 一级汉字，3755 字，约 190KB）。
 *
 * n4r2 用不了它：1920K 的 app 分区放不下第二份中文字库（实测带上就超限 19.7KB）。
 * 那边退回 lv_font_unscii_16（纯 ASCII 16px，与列表页序号同一套，零额外占用），
 * 代价是中文 ROM 名显示为空白 —— 游戏照常能跑，GB ROM 的 8.3 短名和 homebrew
 * 基本都是 ASCII。GB 自己的界面文案仍是中文，那些字进了 n4r2 的正文子集
 * （gen_fonts.py 不再把 gb 排除在 n4r2 之外）。
 */
static const lv_font_t *gb_pg_font_name(void)
{
#if (SYS_NFC_ENABLE == 1)
    return &ui_font_wallet_name;
#else
    return &lv_font_unscii_16;
#endif
}

#if CONFIG_FILM_UI_INK
/*********************************************************************
 * Ink 墨水屏冰箱贴皮肤：游戏选择页（黄卡卡带清单）
 *
 * 版式见 .output/ink-gb/mock.py：
 *   头部  GB 黑药丸 + 右上「01 / 07」+ 84px「游戏」+ 160×160 掌机图标 + 英文小标
 *   齿孔虚线
 *   列表  7 行卡带窗：18px 墨体序号 + 文件名，选中行整行黑胶囊反白，未选行细线
 *   实线 + 「当前」黑药丸 + 完整文件名
 *   底部  两行手柄提示；出现启动失败/已退出提示时让位给提示条
 * 所有内容都在黄卡活区（24,76,432,588）内，mono 差分只擦黄卡。
 *********************************************************************/

static lv_obj_t *gb_ink_fill_box(lv_obj_t *parent, int x, int y, int w, int h, int r)
{
    lv_obj_t *o = gb_pg_box(parent, x, y, w, h);

    lv_obj_set_style_bg_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

static lv_obj_t *gb_ink_ring_box(lv_obj_t *parent, int x, int y, int w, int h, int r,
                                 int border_w)
{
    lv_obj_t *o = gb_pg_box(parent, x, y, w, h);

    lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(o, border_w, LV_PART_MAIN);
    lv_obj_set_style_border_color(o, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_radius(o, r, LV_PART_MAIN);
    return o;
}

/* 齿孔虚线：8px 小段每 15px 排一段（表头与列表之间） */
static void gb_ink_perf_line(lv_obj_t *parent, int x, int y, int w, int h)
{
    int dx;

    for(dx = 0; dx < w; dx += 15)
    {
        int dw = w - dx;

        if(dw > 8) dw = 8;
        if(dw < 2) break;
        (void)gb_ink_fill_box(parent, x + dx, y, dw, h, 0);
    }
}

/* 卡外静态墨迹：与主菜单 / 时钟 / 设置页同款（卡套描边、挂孔、FRIDGE TAG、底部提示） */
static void gb_ink_build_static(lv_obj_t *root, uint8_t en)
{
    lv_obj_t *o;

    (void)gb_ink_ring_box(root, 12, 64, 456, 616, 44, 3);
    (void)gb_ink_ring_box(root, 193, 45, 46, 30, 11, 3);
    (void)gb_ink_ring_box(root, 210, 56, 12, 12, 6, 2);

    o = gb_pg_label(root, &ui_font_14, lv_color_black(), "FRIDGE TAG");
    lv_obj_set_style_text_letter_space(o, 3, LV_PART_MAIN);
    lv_obj_set_pos(o, 22, 18);

    if(en)
    {
        o = gb_pg_label(root, &lv_font_unscii_8, lv_color_black(),
                        "UP/DOWN SELECT  ENTER PLAY  DBL BACK");
        lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -14);
    }
    else
    {
        o = gb_pg_label(root, &ui_font_18, lv_color_black(),
                        "上下选游戏 · 确认开始 · 双击返回");
        lv_obj_align(o, LV_ALIGN_BOTTOM_MID, 0, -8);
    }
}

static void gb_ink_build_card(lv_obj_t *root, uint8_t en)
{
    lv_obj_t *card = gb_pg_box(root, GB_INK_CARD_X, GB_INK_CARD_Y,
                               GB_INK_CARD_W, GB_INK_CARD_H);
    lv_obj_t *o;
    lv_obj_t *tag;
    int i;

    /* 左上黑药丸「GB」 */
    tag = gb_ink_fill_box(card, 22, 16, 66, 34, 11);
    o = gb_pg_label(tag, &lv_font_unscii_16, lv_color_white(), "GB");
    lv_obj_set_style_text_letter_space(o, 3, LV_PART_MAIN);
    lv_obj_center(o);

    /* 右上计数：01 / 07（18px 墨体数字，和时钟数字同一套） */
    m_ink_counter = gb_pg_label(card, &ui_font_18, lv_color_black(), "00 / 00");
    lv_obj_align(m_ink_counter, LV_ALIGN_TOP_RIGHT, -22, 19);

    /* 主标题：中文 84px 大字（与主菜单 app 名同款），英文用现成的 Montserrat 36 */
    o = gb_pg_label(card, en ? &lv_font_montserrat_36 : &ui_font_84,
                    lv_color_black(), app_text("游戏", "GAME"));
    lv_obj_set_pos(o, 22, en ? 98 : 64);

    /* 掌机图标：Ink 手绘 160×160，1:1 不缩放 */
    m_ink_icon = lv_image_create(card);
    lv_obj_set_pos(m_ink_icon, GB_INK_ICON_X, GB_INK_ICON_Y);
    lv_image_set_scale(m_ink_icon, GB_INK_ICON_SCALE);
    lv_image_set_antialias(m_ink_icon, false);
    {
        const void *src = ui_assets_icon(UI_ICON_GB);

        if(src != NULL)
        {
            lv_image_set_src(m_ink_icon, src);
        }
    }

    /* 英文技术小标（UNSCII 8，和 FRIDGE TAG 同一档） */
    o = gb_pg_label(card, &lv_font_unscii_8, lv_color_black(), "GAME BOY / SD CARD");
    lv_obj_set_style_text_letter_space(o, 1, LV_PART_MAIN);
    lv_obj_set_pos(o, 22, 181);

    /* 齿孔虚线 */
    gb_ink_perf_line(card, 22, GB_INK_PERF_Y, 388, 2);

    /* 7 行卡带窗 */
    for(i = 0; i < GB_INK_ROWS; i++)
    {
        gb_ink_row_t *r = &m_ink_rows[i];

        r->row = gb_pg_box(card, GB_INK_ROW_X, GB_INK_LIST_Y + i * GB_INK_ROW_PITCH,
                           GB_INK_ROW_W, GB_INK_ROW_H);
        lv_obj_set_style_radius(r->row, 10, LV_PART_MAIN);
        lv_obj_set_style_bg_color(r->row, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(r->row, LV_OPA_TRANSP, LV_PART_MAIN);

        r->num = gb_pg_label(r->row, &ui_font_18, lv_color_black(), "01");
        lv_obj_align(r->num, LV_ALIGN_LEFT_MID, GB_INK_NUM_X, 0);

        r->name = gb_pg_label(r->row, gb_pg_font_name(), lv_color_black(), "");
        lv_obj_set_width(r->name, GB_INK_ROW_W - GB_INK_NAME_X - 10);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);
        lv_obj_align(r->name, LV_ALIGN_LEFT_MID, GB_INK_NAME_X, 0);

        r->sep = gb_ink_fill_box(r->row, GB_INK_SEP_X, GB_INK_ROW_H - 1,
                                 GB_INK_SEP_W, 1, 0);
    }

    /* 空目录面板（默认隐藏）：圆角描边 + 两行居中说明 */
    m_ink_empty = gb_ink_ring_box(card, 22, GB_INK_EMPTY_Y, 388, GB_INK_EMPTY_H, 20, 2);
    o = gb_pg_label(m_ink_empty, &ui_font_18, lv_color_black(),
                    app_text("SD 卡里没有游戏文件", "NO GAME FILES ON SD"));
    lv_obj_set_width(o, 388);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_pos(o, 0, 36);
    o = gb_pg_label(m_ink_empty, &ui_font_14, lv_color_black(),
                    app_text("用 ForFilm 上传到 /sdcard/gb",
                             "UPLOAD TO /SDCARD/GB VIA FORFILM"));
    lv_obj_set_width(o, 388);
    lv_obj_set_style_text_align(o, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_pos(o, 0, 66);
    lv_obj_set_hidden(m_ink_empty, true);

    /* 列表与「当前」之间的通栏实线 */
    (void)gb_ink_fill_box(card, 22, GB_INK_RULE_Y, 388, 2, 0);

    /* 「当前」行：黑药丸标签 + 完整文件名（列表里可能被截断） */
    m_ink_detail = gb_pg_box(card, 22, GB_INK_DETAIL_Y, 388, GB_INK_DETAIL_H);
    tag = gb_ink_fill_box(m_ink_detail, 0, 0, GB_INK_DETAIL_TAG_W, GB_INK_DETAIL_H, 9);
    o = gb_pg_label(tag, en ? &lv_font_unscii_8 : &ui_font_14, lv_color_white(),
                    app_text("当前", "ACTIVE"));
    lv_obj_center(o);
    m_ink_detail_name = gb_pg_label(m_ink_detail, gb_pg_font_name(), lv_color_black(), "");
    lv_obj_set_width(m_ink_detail_name, GB_INK_DETAIL_NAME_W);
    lv_label_set_long_mode(m_ink_detail_name, LV_LABEL_LONG_DOT);
    lv_obj_align(m_ink_detail_name, LV_ALIGN_LEFT_MID, GB_INK_DETAIL_NAME_X, 0);

    /* 底部两行手柄提示（默认显示） */
    m_ink_hints = gb_pg_box(card, 22, GB_INK_HINTS_Y, 388, 44);
    o = gb_pg_label(m_ink_hints, &ui_font_18, lv_color_black(),
                    app_text("手柄方向键选卡 · A / START 开始",
                             "PAD D-PAD SELECT  A/START PLAY"));
    lv_obj_set_pos(o, 0, 0);
    o = gb_pg_label(m_ink_hints, &ui_font_18, lv_color_black(),
                    app_text("B / EXIT 返回 · L+R 长按退出游戏",
                             "B/EXIT BACK  HOLD L+R QUIT GAME"));
    lv_obj_set_pos(o, 0, 22);

    /* 底部提示条（默认隐藏；显示时隐藏手柄提示，二者占同一块区域） */
    m_ink_notice = gb_pg_box(card, 22, GB_INK_NOTICE_Y, 388, GB_INK_NOTICE_H);
    tag = gb_ink_fill_box(m_ink_notice, 0, 0, GB_INK_DETAIL_TAG_W, GB_INK_NOTICE_H, 8);
    m_ink_notice_tag = gb_pg_label(tag, en ? &lv_font_unscii_8 : &ui_font_14,
                                   lv_color_white(), app_text("提示", "INFO"));
    lv_obj_center(m_ink_notice_tag);
    m_ink_notice_text = gb_pg_label(m_ink_notice, &ui_font_14, lv_color_black(), "");
    lv_obj_set_width(m_ink_notice_text, GB_INK_DETAIL_NAME_W);
    lv_label_set_long_mode(m_ink_notice_text, LV_LABEL_LONG_DOT);
    lv_obj_align(m_ink_notice_text, LV_ALIGN_LEFT_MID, GB_INK_DETAIL_NAME_X, 0);
    lv_obj_set_hidden(m_ink_notice, true);
}

/* 选中索引换了：只改黄卡内行文字/配色与当前项（不重建控件） */
static void gb_ink_apply_sel(void)
{
    const int count = (int)m_rom_count;
    int start = 0;
    int i;
    bool empty;

    if(m_pg_sel >= m_rom_count && count > 0)
    {
        m_pg_sel = (uint16_t)(count - 1);
    }

    if(count > GB_INK_ROWS)
    {
        start = (int)m_pg_sel - GB_INK_ROWS / 2;
        if(start > count - GB_INK_ROWS) start = count - GB_INK_ROWS;
        if(start < 0) start = 0;
    }

    for(i = 0; i < GB_INK_ROWS; i++)
    {
        gb_ink_row_t *r = &m_ink_rows[i];
        const int idx = start + i;
        const int selected = (idx == (int)m_pg_sel);

        if(r->row == NULL) continue;
        if(idx >= count)
        {
            lv_obj_set_hidden(r->row, true);
            continue;
        }
        lv_obj_set_hidden(r->row, false);

        lv_label_set_text_fmt(r->num, "%02u", (unsigned)(idx + 1));
        lv_label_set_text(r->name, m_roms[idx]);

        /* 选中行：整行黑胶囊反白（露出黄卡字）；未选行黑字 */
        lv_obj_set_style_bg_opa(r->row, selected ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_text_color(r->num,  selected ? lv_color_white() : lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_text_color(r->name, selected ? lv_color_white() : lv_color_black(), LV_PART_MAIN);

        /* 选中行反色自带边界；末行下方紧接通栏实线，也不留细线免得双线 */
        if(r->sep != NULL)
        {
            lv_obj_set_hidden(r->sep, selected || idx == count - 1 || i == GB_INK_ROWS - 1);
        }
    }

    empty = (count == 0);
    if(m_ink_counter != NULL)
    {
        if(empty)
        {
            lv_label_set_text(m_ink_counter, "00 / 00");
        }
        else
        {
            lv_label_set_text_fmt(m_ink_counter, "%02u / %02u",
                                  (unsigned)(m_pg_sel + 1), (unsigned)count);
        }
    }
    if(m_ink_empty != NULL) lv_obj_set_hidden(m_ink_empty, !empty);
    if(m_ink_detail != NULL) lv_obj_set_hidden(m_ink_detail, empty);
    if(m_ink_hints != NULL) lv_obj_set_hidden(m_ink_hints, empty || m_ink_notice_on);
    if(!empty && m_ink_detail_name != NULL)
    {
        lv_label_set_text(m_ink_detail_name, m_roms[m_pg_sel]);
    }
}

static void gb_ink_notice_ex(const char *txt, int len, bool info)
{
    char buf[64];

    if(m_ink_notice == NULL || txt == NULL) return;
    if(len <= 0) len = (int)strlen(txt);
    if(len >= (int)sizeof(buf)) len = (int)sizeof(buf) - 1;

    memcpy(buf, txt, (size_t)len);
    buf[len] = '\0';

    if(m_ink_notice_tag != NULL)
    {
        lv_label_set_text(m_ink_notice_tag,
                          info ? app_text("提示", "INFO") : app_text("失败", "FAILED"));
    }
    if(m_ink_notice_text != NULL) lv_label_set_text(m_ink_notice_text, buf);
    lv_obj_set_hidden(m_ink_notice, false);
    m_ink_notice_on = 1;
    if(m_ink_hints != NULL) lv_obj_set_hidden(m_ink_hints, true);
}

static void gb_ink_notice_clear(void)
{
    if(m_ink_notice == NULL) return;
    lv_obj_set_hidden(m_ink_notice, true);
    m_ink_notice_on = 0;
    if(m_ink_hints != NULL) lv_obj_set_hidden(m_ink_hints, (m_rom_count == 0));
}
#endif /* CONFIG_FILM_UI_INK */

/* 选中索引换了：整页与之相关的控件一起更新（不重建控件，LVGL 只重绘脏区） */
static void gb_pg_apply_sel(void)
{
#if CONFIG_FILM_UI_INK
    gb_ink_apply_sel();
#else
    const int count = (int)m_rom_count;
    int start = 0;

    if(m_pg_sel >= m_rom_count && count > 0)
    {
        m_pg_sel = (uint16_t)(count - 1);
    }

    if(count > GB_PG_ROWS)
    {
        start = (int)m_pg_sel - GB_PG_ROWS / 2;
        if(start > count - GB_PG_ROWS) start = count - GB_PG_ROWS;
        if(start < 0) start = 0;
    }

    for(int i = 0; i < GB_PG_ROWS; i++)
    {
        gb_row_t *r = &m_pg_rows[i];
        const int idx = start + i;

        if(idx >= count)
        {
            lv_obj_set_hidden(r->row, true);
            continue;
        }
        lv_obj_set_hidden(r->row, false);

        const int selected = (idx == (int)m_pg_sel);

        lv_label_set_text_fmt(r->num, "%02d", idx + 1);
        lv_label_set_text(r->name, m_roms[idx]);

        /* 选中行：整行实心反白（与主菜单的选中卡片同一语汇） */
        lv_obj_set_style_bg_opa(r->row, selected ? LV_OPA_COVER : LV_OPA_TRANSP, LV_PART_MAIN);
        lv_obj_set_style_text_color(r->num,  selected ? lv_color_white() : lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_text_color(r->name, selected ? lv_color_white() : lv_color_black(), LV_PART_MAIN);

        /* 反色行自带边界，分隔线留着会切一刀 */
        if(selected) lv_obj_set_hidden(r->sep, true);
        else         lv_obj_set_hidden(r->sep, false);
    }

    if(count == 0)
    {
        lv_label_set_text(m_pg_counter, "00 / 00");
        lv_label_set_text(m_pg_active_name, app_text("没有游戏文件", "NO ROM"));
        lv_obj_set_hidden(m_pg_empty_hint, false);
    }
    else
    {
        lv_label_set_text_fmt(m_pg_counter, "%02u / %02u",
                              (unsigned)(m_pg_sel + 1), (unsigned)count);
        lv_label_set_text(m_pg_active_name, m_roms[m_pg_sel]);
        lv_obj_set_hidden(m_pg_empty_hint, true);
    }
#endif
}

/* 启动失败的提示条：黑底标签 + 一行原因（与主菜单的"进入失败"同一套语汇） */
/**
 * @brief 提示条（底部一行）
 *
 * @param info true = 中性提示（用户主动退出游戏），false = 启动/运行失败
 *
 * 两种语义共用同一条占位：它会盖住面板的最后一行，所以只在需要时显示。
 */
static void gb_pg_notice_ex(const char *txt, int len, bool info)
{
#if CONFIG_FILM_UI_INK
    gb_ink_notice_ex(txt, len, info);
#else
    char buf[64];

    if(txt == NULL) return;
    if(len <= 0) len = (int)strlen(txt);
    if(len >= (int)sizeof(buf)) len = (int)sizeof(buf) - 1;

    memcpy(buf, txt, (size_t)len);
    buf[len] = '\0';

    if(m_pg_notice_tag != NULL)
    {
        lv_label_set_text(m_pg_notice_tag,
                          info ? app_text("提示", "INFO") : app_text("失败", "FAILED"));
    }

    lv_label_set_text(m_pg_notice_text, buf);
    lv_obj_set_hidden(m_pg_notice_row, false);
#endif
}

static void gb_pg_notice(const char *txt, int len)
{
    gb_pg_notice_ex(txt, len, false);
}

static void gb_pg_notice_clear(void)
{
#if CONFIG_FILM_UI_INK
    gb_ink_notice_clear();
#else
    if(m_pg_notice_row != NULL) lv_obj_set_hidden(m_pg_notice_row, true);
#endif
}

/* 上下移动：循环翻页（第一项再往上 = 最后一项），并落盘选中项 */
static void gb_pg_move(int dir)
{
    if(m_rom_count == 0) return;

    if(dir < 0) m_pg_sel = (m_pg_sel == 0) ? (uint16_t)(m_rom_count - 1) : (uint16_t)(m_pg_sel - 1);
    else        m_pg_sel = (uint16_t)((m_pg_sel + 1) % m_rom_count);

    gb_pg_notice_clear();
    gb_pg_apply_sel();

    if(app_manager_post_ui_msg(APP_UI_REQ_GB_SEL, &m_pg_sel, sizeof(m_pg_sel)) != 0)
    {
        sys_logw(GB_TAG, "sel request queue full");
    }
}

static void gb_pg_play(void)
{
    if(m_playing || m_rom_count == 0) return;
    gb_pg_notice_clear();

    if(app_manager_post_ui_msg(APP_UI_REQ_GB_PLAY, &m_pg_sel, sizeof(m_pg_sel)) != 0)
    {
        gb_pg_notice(app_text("设备忙，请再按一次确认", "BUSY, ENTER AGAIN"), 0);
        sys_logw(GB_TAG, "play request queue full");
    }
}

/**
 * @brief 手机全屏手柄轮询（100ms）
 *
 * 游戏里面板归直绘，本定时器根本不会被驱动；回到列表后也有一段冷却期，
 * 免得游戏期间按下的 A/START 边沿把游戏又拉起来。按住上/下会自动重复：
 * 首次 600ms 后每 200ms 走一格，与旧版 tick 里的手感保持一致。
 */
static void gb_pg_pad_tick_cb(lv_timer_t *timer)
{
    (void)timer;

    const int64_t now = esp_timer_get_time();

    if(m_playing)
    {
        m_pg_was_playing = 1;
        return;
    }

    if(m_pg_was_playing)
    {
        /* 刚从游戏回到列表：清掉残留边沿，冷却期内不接受手柄 */
        m_pg_was_playing = 0;
        m_pg_pad_arm_us  = now + (int64_t)GB_PAD_REARM_US;
        (void)service_gamepad_take_pressed();
        return;
    }
    if(now < m_pg_pad_arm_us)
    {
        (void)service_gamepad_take_pressed();
        return;
    }

    if(m_rom_count == 0)
    {
        (void)service_gamepad_take_pressed();
        return;
    }

    const uint16_t p = service_gamepad_is_live(GB_PAD_STALE_MS) ? service_gamepad_get() : 0;
    uint16_t pressed = service_gamepad_take_pressed();

    if(!service_gamepad_is_live(GB_PAD_STALE_MS)) pressed = 0;

    if(p & (SERVICE_GAMEPAD_UP | SERVICE_GAMEPAD_DOWN))
    {
        int dir = 0;

        if(pressed & SERVICE_GAMEPAD_UP)        dir = -1;
        else if(pressed & SERVICE_GAMEPAD_DOWN) dir = +1;
        else
        {
            m_pg_nav_acc = (uint16_t)(m_pg_nav_acc + GB_NAV_TICK_MS);
            const uint16_t need = m_pg_nav_repeating ? GB_NAV_REPEAT_MS : GB_NAV_DELAY_MS;

            if(m_pg_nav_acc >= need)
            {
                m_pg_nav_acc = 0;
                m_pg_nav_repeating = 1;
                dir = (p & SERVICE_GAMEPAD_UP) ? -1 : +1;
            }
        }

        if(pressed & (SERVICE_GAMEPAD_UP | SERVICE_GAMEPAD_DOWN)) m_pg_nav_acc = 0;
        if(dir != 0) gb_pg_move(dir);
    }
    else
    {
        m_pg_nav_acc = 0;
        m_pg_nav_repeating = 0;
    }

    if(pressed & (SERVICE_GAMEPAD_EXIT | SERVICE_GAMEPAD_B))
    {
        /* 手柄的「退出游戏」键（B 键同义，列表页里它没有别的用途）等同返回：
           交给 app 任务走标准 BACK 路径（它会自己判是否在游戏里，
           从而决定"停游戏回列表"还是"回主菜单"） */
        if(app_manager_post_ui_msg(APP_UI_REQ_GB_QUIT, NULL, 0) != 0)
        {
            sys_logw(GB_TAG, "quit request queue full");
        }
        return;
    }

    if(pressed & (SERVICE_GAMEPAD_START | SERVICE_GAMEPAD_A)) gb_pg_play();
}

#if CONFIG_FILM_UI_INK
static void gb_ink_create(lv_obj_t *root)
{
    uint8_t *frame;
    const uint8_t en = (app_language_get() == APP_LANGUAGE_EN) ? 1u : 0u;

    memset(m_ink_rows, 0, sizeof(m_ink_rows));
    m_ink_counter = NULL;
    m_ink_icon = NULL;
    m_ink_empty = NULL;
    m_ink_detail = NULL;
    m_ink_detail_name = NULL;
    m_ink_hints = NULL;
    m_ink_notice = NULL;
    m_ink_notice_tag = NULL;
    m_ink_notice_text = NULL;
    m_ink_theme_live = 0;
    m_ink_notice_on = 0;
    m_pg_pad_timer = NULL;
    m_pg_nav_acc = 0;
    m_pg_nav_repeating = 0;
    m_pg_was_playing = 0;
    m_pg_pad_arm_us = 0;
    m_pg_sel = (m_sel < m_rom_count) ? m_sel : 0;

    /* 彩底层：纸板底 + 白卡套 + 黄卡 + 挂绳（纯色，无抖动） */
    frame = ui_display_bg_begin();
    if(frame != NULL)
    {
        ui_bg_menu(frame);
        ui_display_bg_commit();
        m_ink_theme_live = 1;
    }
    else
    {
        /* 彩底画布申请失败：退化为纯 mono 页，功能不受影响 */
        sys_loge(GB_TAG, "background canvas unavailable, fallback to mono page");
    }

    gb_ink_build_static(root, en);
    gb_ink_build_card(root, en);

    /* 先按已知的（可能过期的）数量摆一次，随后向 app 任务要一份新快照 */
    gb_ink_apply_sel();
    (void)app_manager_post_ui_msg(APP_UI_REQ_GB_LIST, NULL, 0);

    m_pg_pad_timer = lv_timer_create(gb_pg_pad_tick_cb, GB_NAV_TICK_MS, NULL);
    if(m_pg_pad_timer == NULL)
    {
        sys_loge(GB_TAG, "create pad timer failed");
    }

    sys_logi(GB_TAG, "create ink list page (%u rom(s))", (unsigned)m_rom_count);
}

static void gb_ink_destroy(void)
{
    /* 定时器不在 root 对象树里，必须自己删；否则会挂在已销毁的控件上 */
    if(m_pg_pad_timer != NULL)
    {
        lv_timer_delete(m_pg_pad_timer);
        m_pg_pad_timer = NULL;
    }

    /* 游戏还在跑就被切走（BLE 换 app / 休眠）：先停任务、放 PSRAM */
    gb_stop_game();
    gb_free_buffers();

    m_ink_counter = NULL;
    m_ink_icon = NULL;
    m_ink_empty = NULL;
    m_ink_detail = NULL;
    m_ink_detail_name = NULL;
    m_ink_hints = NULL;
    m_ink_notice = NULL;
    m_ink_notice_tag = NULL;
    m_ink_notice_text = NULL;
    memset(m_ink_rows, 0, sizeof(m_ink_rows));

    if(m_ink_theme_live)
    {
        ui_display_bg_clear();
        m_ink_theme_live = 0;
    }
    sys_logi(GB_TAG, "destroy ink list page");
}
#endif /* CONFIG_FILM_UI_INK */

static void gb_pg_create(lv_obj_t *root)
{
#if CONFIG_FILM_UI_INK
    gb_ink_create(root);
#else
    lv_obj_t *body;
    lv_obj_t *header;
    lv_obj_t *spacer;
    lv_obj_t *active;
    lv_obj_t *tag;
    lv_obj_t *panel;
    lv_obj_t *empty;
    const char *exit_hint;

    memset(m_pg_rows, 0, sizeof(m_pg_rows));
    m_pg_active_name = NULL;
    m_pg_counter = NULL;
    m_pg_empty_hint = NULL;
    m_pg_notice_row = NULL;
    m_pg_notice_tag = NULL;
    m_pg_notice_text = NULL;
    m_pg_pad_timer = NULL;
    m_pg_nav_acc = 0;
    m_pg_nav_repeating = 0;
    m_pg_was_playing = 0;
    m_pg_pad_arm_us = 0;
    m_pg_sel = (m_sel < m_rom_count) ? m_sel : 0;

    /* ============ 外壳：顶部状态栏 + 底部提示行 ============ */
    app_shell_build(root,
                    app_text("上下选择  确认开始  返回退出", "UP/DOWN SELECT  ENTER PLAY  BACK EXIT"),
                    app_text("游戏", "GAME"), &m_shell);
    if(app_language_get() != APP_LANGUAGE_EN)
    {
        /* 外壳默认用 8px 点阵（英文语境），中文正文要换 14px 子集 */
        lv_obj_set_style_text_font(m_shell.hint_label, &ui_font_14, LV_PART_MAIN);
        lv_obj_set_style_text_font(m_shell.page_label, &ui_font_14, LV_PART_MAIN);
    }

    /* ============ 正文：夹在状态栏与提示行之间 ============ */
    body = lv_obj_create(root);
    lv_obj_remove_style_all(body);
    lv_obj_set_scrollable(body, false);
    lv_obj_set_size(body, LV_PCT(100), LV_PCT(100));
    lv_obj_set_style_pad_top(body, SHELL_BODY_TOP, LV_PART_MAIN);
    lv_obj_set_style_pad_bottom(body, SHELL_BODY_BOTTOM, LV_PART_MAIN);
    lv_obj_set_style_pad_hor(body, SHELL_BODY_PAD_X, LV_PART_MAIN);

    /* ---- 表头：选择游戏 ──────── 01 / 08 ---- */
    header = gb_pg_box(body, 0, 0, GB_PG_W, GB_PG_HEADER_H);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(header, 8, LV_PART_MAIN);
    gb_pg_label(header, app_font_body(), lv_color_black(),
                app_text("选择游戏", "SELECT GAME"));

    /* 弹性横线：宽度全交给 flex 分配（显式给宽度会与分配到的空间叠加而溢出） */
    spacer = gb_pg_rule(header, 0, 0, 0);
    lv_obj_set_width(spacer, 0);
    lv_obj_set_flex_grow(spacer, 1);

    m_pg_counter = gb_pg_label(header, &lv_font_unscii_8, lv_color_black(), "00 / 00");

    /* ---- 表头下的通栏横线 ---- */
    (void)gb_pg_rule(body, 0, GB_PG_RULE1_Y, GB_PG_W);

    /* ---- ROM 列表：8 行窗口，选中行实心反白 ---- */
    for(int i = 0; i < GB_PG_ROWS; i++)
    {
        gb_row_t *r = &m_pg_rows[i];

        r->row = gb_pg_box(body, 0, GB_PG_LIST_Y + i * GB_PG_ROW_H, GB_PG_W, GB_PG_ROW_H);
        lv_obj_set_style_bg_color(r->row, lv_color_black(), LV_PART_MAIN);
        lv_obj_set_style_bg_opa(r->row, LV_OPA_TRANSP, LV_PART_MAIN);

        r->num = gb_pg_label(r->row, &lv_font_unscii_16, lv_color_black(), "00");
        lv_obj_set_pos(r->num, GB_PG_ROM_NUM_X, 14);

        r->name = gb_pg_label(r->row, gb_pg_font_name(), lv_color_black(), "");
        lv_obj_set_pos(r->name, GB_PG_ROM_NAME_X, 11);
        lv_obj_set_size(r->name, GB_PG_W - GB_PG_ROM_NAME_X - 10, 22);
        lv_label_set_long_mode(r->name, LV_LABEL_LONG_DOT);

        r->sep = gb_pg_rule(r->row, 0, GB_PG_ROW_H - 1, GB_PG_W);
    }

    /* ---- 空目录提示（有 ROM 时隐藏，占列表区域中间） ---- */
    empty = gb_pg_box(body, 0, GB_PG_LIST_Y + 96, GB_PG_W, 96);
    m_pg_empty_hint = empty;
    {
        lv_obj_t *l1 = gb_pg_label(empty, app_font_body(), lv_color_black(),
                                   app_text("SD 卡里没有游戏文件", "NO GAME FILES ON SD"));
        lv_obj_t *l2 = gb_pg_label(empty, app_font_small(), lv_color_black(),
                                   app_text("用 ForFilm 上传到 /sdcard/gb",
                                            "UPLOAD TO /SDCARD/GB VIA FORFILM"));

        lv_obj_set_pos(l1, 0, 0);
        lv_obj_set_pos(l2, 0, 30);
    }
    lv_obj_set_hidden(empty, true);

    /* ---- 列表与详情之间的横线 ---- */
    (void)gb_pg_rule(body, 0, GB_PG_RULE2_Y, GB_PG_W);

    /* ---- ACTIVE 行：黑底标签 + 完整文件名（列表里可能被截断） ---- */
    active = gb_pg_box(body, 0, GB_PG_ACTIVE_Y, GB_PG_W, GB_PG_ACTIVE_H);
    tag = gb_pg_box(active, 0, 9, 62, 22);
    lv_obj_set_style_bg_color(tag, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_center(gb_pg_label(tag, app_font_body(), lv_color_white(),
                              app_text("当前", "ACTIVE")));

    m_pg_active_name = gb_pg_label(active, gb_pg_font_name(), lv_color_black(), "");
    lv_obj_set_pos(m_pg_active_name, 74, 9);
    lv_obj_set_size(m_pg_active_name, GB_PG_W - 74, 22);
    lv_label_set_long_mode(m_pg_active_name, LV_LABEL_LONG_DOT);

    /* ---- 操作说明面板：描边方框 + 四行说明（手柄 / 物理键分开写） ---- */
    panel = gb_pg_box(body, 0, GB_PG_PANEL_Y, GB_PG_W, GB_PG_PANEL_H);
    lv_obj_set_style_border_width(panel, 1, LV_PART_MAIN);
    lv_obj_set_style_border_color(panel, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_pad_all(panel, 10, LV_PART_MAIN);

    exit_hint = (HAL_INPUT_HAS_BACK_KEY)
                    ? app_text("机身返回键 也能退出", "HW BACK KEY  EXIT")
                    : app_text("双击机身确认键 也能退出", "DOUBLE ENTER  EXIT");

    {
        const char *lines[4] = {
            app_text("方向键 移动    A/B 动作", "PAD  D-PAD MOVE  A/B ACTION"),
            app_text("START 开始   SELECT 选择   B 返回", "START RUN  SELECT MENU  B BACK"),
            app_text("手柄「退出游戏」键  或 L+R 长按", "PAD EXIT KEY  OR  HOLD L+R"),
            exit_hint,
        };

        for(int i = 0; i < 4; i++)
        {
            lv_obj_t *l = gb_pg_label(panel, app_font_body(), lv_color_black(), lines[i]);

            lv_obj_set_pos(l, 0, i * GB_PG_PANEL_LINE_H);
        }
    }

    /* ---- 启动失败提示（默认隐藏） ---- */
    m_pg_notice_row = gb_pg_box(body, 0, GB_PG_NOTICE_Y, GB_PG_W, GB_PG_NOTICE_H);
    tag = gb_pg_box(m_pg_notice_row, 0, 6, 62, 22);
    lv_obj_set_style_bg_color(tag, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(tag, LV_OPA_COVER, LV_PART_MAIN);
    m_pg_notice_tag = gb_pg_label(tag, app_font_body(), lv_color_white(),
                                  app_text("提示", "INFO"));
    lv_obj_center(m_pg_notice_tag);

    m_pg_notice_text = gb_pg_label(m_pg_notice_row, app_font_body(), lv_color_black(), "");
    lv_obj_set_pos(m_pg_notice_text, 74, 10);
    lv_obj_set_size(m_pg_notice_text, GB_PG_W - 74, 22);
    lv_label_set_long_mode(m_pg_notice_text, LV_LABEL_LONG_DOT);
    lv_obj_set_hidden(m_pg_notice_row, true);

    /* 先按已知的（可能过期的）数量摆一次，随后向 app 任务要一份新快照 */
    gb_pg_apply_sel();
    (void)app_manager_post_ui_msg(APP_UI_REQ_GB_LIST, NULL, 0);

    m_pg_pad_timer = lv_timer_create(gb_pg_pad_tick_cb, GB_NAV_TICK_MS, NULL);
    if(m_pg_pad_timer == NULL)
    {
        sys_loge(GB_TAG, "create pad timer failed");
    }

    /* 状态栏（电量 / WiFi / 蓝牙 / 居中时间）由外壳自己维护 */
    app_shell_request_status();
    app_shell_start_tick(&m_shell, NULL);

    sys_logi(GB_TAG, "create list page (%u rom(s))", (unsigned)m_rom_count);
#endif
}

static void gb_pg_destroy(void)
{
#if CONFIG_FILM_UI_INK
    gb_ink_destroy();
#else
    /* 定时器不在 root 对象树里，必须自己删；否则会挂在已销毁的控件上 */
    if(m_pg_pad_timer != NULL)
    {
        lv_timer_delete(m_pg_pad_timer);
        m_pg_pad_timer = NULL;
    }

    /* 游戏还在跑就被切走（BLE 换 app / 休眠）：先停任务、放 PSRAM。
       这里不恢复 UI 输出——页面马上要被拆掉了。 */
    gb_stop_game();
    gb_free_buffers();

    m_pg_active_name = NULL;
    m_pg_counter = NULL;
    m_pg_empty_hint = NULL;
    m_pg_notice_row = NULL;
    m_pg_notice_tag = NULL;
    m_pg_notice_text = NULL;
    memset(m_pg_rows, 0, sizeof(m_pg_rows));

    app_shell_release(&m_shell);
    sys_logi(GB_TAG, "destroy list page");
#endif
}

static void gb_pg_on_msg(uint32_t cmd, const void *data, uint8_t len)
{
    if(cmd == APP_UI_MSG_GB_LIST && data != NULL && len >= sizeof(gb_list_msg_t))
    {
        const gb_list_msg_t *l = (const gb_list_msg_t *)data;

        m_pg_sel = l->sel;
        gb_pg_apply_sel();
        return;
    }

    if(cmd == APP_UI_MSG_GB_ERR && data != NULL)
    {
        gb_pg_notice((const char *)data, len);
        return;
    }

    if(cmd == APP_UI_MSG_GB_EXIT)
    {
        gb_pg_notice_ex(app_text("已退出游戏", "GAME CLOSED"), 0, true);
        return;
    }

    (void)app_shell_handle_msg(&m_shell, cmd, data, len);
}

static void gb_pg_on_key(input_press_type_t key)
{
    if(m_playing) return;      /* 游戏进行中：物理键不参与列表导航 */

    switch(key)
    {
    /* 方向与主菜单 / 宠物页一致：上 = 下一项，下 = 上一项（硬件摇杆的
       INPUT_PRESS_UP 就是"往下走"，别按字面理解成"选中项上移"） */
    case INPUT_PRESS_UP:    gb_pg_move(+1); break;
    case INPUT_PRESS_DOWN:  gb_pg_move(-1); break;
    case INPUT_PRESS_SHORT: gb_pg_play(); break;
    default: break;
    }
}

/*********************************************************************
 * app 任务侧
 */
static const char *app_gb_enter_block_reason(void)
{
    gb_scan_roms();
    if(m_rom_count == 0) return app_text("SD 卡里没有游戏文件", "NO GB ROM IN SD");
    return NULL;
}

static void app_gb_on_event(const app_event_t *e)
{
    /* UI 消息里只有下面三条是 GB 自己的；其余（状态栏同步等）必须转交给外壳，
       否则状态栏的电量 / WiFi / 蓝牙永远不会更新。 */
    if(e->type == APP_EVT_UI_MSG)
    {
        switch(e->cmd)
        {
        case APP_UI_REQ_GB_LIST:
            gb_scan_roms();
            if(m_rom_count == 0) m_sel = 0;
            else if(m_sel >= m_rom_count) m_sel = (uint16_t)(m_rom_count - 1);

            {
                gb_list_msg_t l = { m_sel, m_rom_count };

                (void)ui_core_post(APP_UI_MSG_GB_LIST, &l, (uint8_t)sizeof(l));
            }
            return;

        case APP_UI_REQ_GB_SEL:
            if(e->len >= sizeof(uint16_t))
            {
                uint16_t sel;

                memcpy(&sel, e->payload, sizeof(sel));
                if(sel < m_rom_count)
                {
                    m_sel = sel;
                    m_state.sel = (uint8_t)(sel < 255 ? sel : 254);
                }
            }
            return;

        case APP_UI_REQ_GB_PLAY:
            if(e->len >= sizeof(uint16_t))
            {
                uint16_t sel;

                memcpy(&sel, e->payload, sizeof(sel));
                if(!gb_start_game(sel)) gb_report_error();
            }
            return;

        case APP_UI_REQ_GB_QUIT:
            /* 手柄「退出游戏」键在列表页的落点：注入一次 BACK，复用框架的
               "先问 on_back、再决定回主菜单"的既有裁决（游戏中也走这条路） */
            app_manager_on_input(INPUT_PRESS_BACK);
            return;

        default:
            break;
        }
    }

    app_shell_on_event(e);   /* 状态栏数据采集 / 回投 */
}

static bool app_gb_on_back(void)
{
    if(!m_playing) return false;   /* 列表页：交回框架退回主菜单 */

    gb_stop_game();
    ui_core_resume();              /* 异步：ui_task 会清场 + 整屏重绘列表页 */
    return true;                    /* 已消费：留在本 app 的列表页 */
}

static bool app_gb_on_double(void)
{
    return app_gb_on_back();       /* 没有 BACK 键的硬件上双击等价于返回 */
}

/**
 * @brief 参数设置（设置页应用参数区 / 预留 BLE 通道）：TLV 列表
 *
 * 只改自己的持久化状态 m_state；载入/落盘由 app_manager 统一处理
 * （app_manager_param_set）。当前设置页只在非游戏状态打开，改完下次进游戏生效。
 */
static void gb_param_set(const uint8_t *tlv, uint8_t len)
{
    uint8_t off = 0;
    app_tlv_t item;

    while(app_tlv_next(tlv, len, &off, &item))
    {
        if(item.tag == APP_GB_TAG_RENDER_MODE)
        {
            if(item.len != 1)
            {
                sys_logw(GB_TAG, "bad len %u for render_mode", item.len);
                continue;
            }
            if(item.val[0] >= APP_GB_RENDER_NUM)
            {
                sys_logw(GB_TAG, "bad render_mode %u", item.val[0]);
                continue;
            }
            m_state.render_mode = item.val[0];
            sys_logi(GB_TAG, "param set: render_mode=%u", (unsigned)m_state.render_mode);
        }
        else
        {
            sys_logw(GB_TAG, "param set: skip unknown tag 0x%02X", item.tag);
        }
    }
}

/**
 * @brief 参数查询：回 TLV 列表（3 字节：TAG + LEN + 模式值）
 */
static uint8_t gb_param_get(uint8_t *out, uint8_t max)
{
    if(max < 3)
    {
        return 0;
    }
    return app_tlv_put_u8(out, APP_GB_TAG_RENDER_MODE, m_state.render_mode);
}

/*********************************************************************
 * APP ENTRY
 */
static const app_ui_ops_t g_gb_ui_ops = {
    .create  = gb_pg_create,
    .destroy = gb_pg_destroy,
    .on_msg  = gb_pg_on_msg,
    .on_key  = gb_pg_on_key,
};

const app_entry_t g_app_gb_entry = {
    .id = APP_ID_GB,
    .name = "gb",
    .data_dir = NULL,
    .keys = APP_KEY_UP | APP_KEY_DOWN | APP_KEY_SHORT,
    .tick_ms = 0,                 /* UI 层 app 不收 tick，页面内行为交给 lv_timer */
    .events = NULL,
    .on_event = app_gb_on_event,
    .enter_block_reason = app_gb_enter_block_reason,
    .layer = APP_LAYER_UI,
    .ui_ops = &g_gb_ui_ops,
    /* 睡后画休眠卡：GB 页面不是常驻展示内容，不保留列表/游戏帧 */
    .sleep_face = APP_SLEEP_FACE_CARD,
    .state = &m_state,
    .state_size = (uint16_t)sizeof(m_state),
    .state_ver = 1,
    .state_default = &GB_STATE_DEFAULT,
    .on_back = app_gb_on_back,
    .on_double = app_gb_on_double,
    .param_ch = 0,                 /* GB 暂无 BLE 参数通道；设置页走 app_manager_param_* */
    .on_param_set = gb_param_set,
    .on_param_get = gb_param_get,
};
