# AGENTS.md

FrameFilm 项目 AI 开发指南。

按当前任务和目标固件查阅下列索引；无需预读全部文档或加载不相关 Skills。结构分析不要求构建或测试；代码变更只验证受影响的功能。

## 项目身份

开源彩色电子纸系列（冰箱贴 / 通行证 / 墨水屏底座 / 信息屏等）。ESP32-S3 为主（另有 ESP32-C3 实验工程）+ EPD + BLE/WiFi/USB，手机传照片显示。

- ESP-IDF v5.5.4 (C) · 微信小程序 (ES5) · Web 工具 ForFilm (ES6) · Flutter（Android 主线 App）· FastAPI + Vue（Film-hub 服务端）
- GPL-3.0 · Git 中文 commit: `type(scope): 描述`
- 六个固件工程：
  - `firmware/frame_film/` — 冰箱贴经典固件，**四机型**（STD / Pro / Max / Still）
  - `firmware/frame_film_ark/` — 通行证版 Ark 与墨水屏冰箱贴 Ink 共用的**单机型**工程，四套配置（`ink`/`ark` UI 皮肤 × `n4r2`/`n16r8` 硬件），见下方「FrameFilm Ark / Ink」
  - `firmware/frame_film_dock/` — 墨水屏底座，见下方「Dock 底座」
  - `firmware/frame_film_info/` — 信息屏基础工程（SSR 薄客户端），见下方「FrameFilmInfo」
  - `firmware/frame_film_c3/` — ESP32-C3 独立实验工程（JD79665AA 四色屏），见下方「FrameFilm C3」
  - `firmware/blu_ink/` — blu-ink 独立板级固件（复用经典固件服务层），见下方「blu-ink」
- **app 框架 / UI 层（`film_app` + `film_ui`）只存在于 `frame_film_ark`**：同一工程编译出 Ark（`FRAMEFILMARK`）与 Ink（`FRAMEFILMINK`）两套 UI 皮肤，都实现 app 通道 BLE 命令（`0x45~0x75` 中的 app / Ark 扩展通道）；`frame_film` 是经典固件，没有这两个组件，也不实现 app 通道命令

## 机型（仅 `frame_film`）

> 本节与下属「屏幕」小节**只适用于 `firmware/frame_film/`**（旧机型维护线）。通行证版 `firmware/frame_film_ark/` 已收敛为单机型，没有机型宏与屏幕切换，见下方「FrameFilm Ark」。

统一固件 `firmware/frame_film/`。硬件版本由两处编译期配置决定：**机型**（`sys_cfg.h`）+ **屏幕**（`hal_epd.h`）。

### 机型（四选一）

| | 基础版 STD | Pro 版 | Max 版 | Still 版 |
|---|---|---|---|---|
| 机型宏 | `FRAMEFILM_STD` | `FRAMEFILM_PRO` | `FRAMEFILM_MAX` | `FRAMEFILM_STILL` |
| sdkconfig | `sdkconfig_std` | `sdkconfig_pro`（另有 n16r8 的 `sdkconfig_pro_n16r8`，配 `partitions_16mb.csv`） | `sdkconfig_max` | `sdkconfig_still` |
| 主板 | 自研 | 自研 | 佳显 ESP32-133C02 开发板 | FrameFilmCommon 自研主板（网表 `Netlist_Common_2026-12-29`） |
| 输入 | 旋转编码器 (GPIO6/4/5) | 三按键 (GPIO4/6/5) | 三按键 (GPIO12/14/13) | 单按键 KEY (GPIO4，低有效；单击=SHORT、长按=LONG) |
| Flash/PSRAM | 16MB / Octal SPI | 4MB / Quad SPI（n16r8 变体 16MB / Octal） | 16MB / Octal SPI | 16MB / Octal SPI |
| RGB LED | WS2812 (GPIO17，2 颗) | WS2812 (GPIO17，2 颗) | 无 | WS2812 (GPIO5，1 颗) |
| 默认屏幕 | E6 3.6" 600×400 | E6 3.68" 792×528 | E6 7.09" 1200×1600 双面板 | E6 7.09" 1200×1600 双面板（固定） |

> 机型差异集中在输入设备、SD/电池/LED 引脚、Flash/PSRAM，代码用 `FRAMEFILM_STD/PRO/MAX/STILL` 宏编译隔离；改机型相关代码时确认各机型分支是否齐全。
>
> **Max 版没有自研主板**，整机直接使用**佳显 ESP32-133C02 开发板**；**Still 版**使用自研主板（见下节），与 Max 并存。

### 屏幕（每机型可从列表选择）

屏幕不与机型绑定：在 `hal_epd.h` 的对应机型分支内，把目标 `EPD_SELECT_E6_*` 置 `1`、其余置 `0` 即可切换。

| 宏 | 屏幕 | 分辨率 | 面板 ID | EPD 驱动 |
|----|------|--------|---------|----------|
| `EPD_SELECT_E6_3_60_600_400` | E6 3.6" | 600×400 | 0x03 | `hal_epd_360.c` |
| `EPD_SELECT_E6_3_68_792_528` | E6 3.68" | 792×528 | 0x01 | `hal_epd_368.c` |
| `EPD_SELECT_E6_3_70_720_480` | E6 3.70" | 720×480 | 0x02 | `hal_epd_370.c` |
| `EPD_SELECT_E6_1_54_240_240` | E6 1.54" | 240×240 | 0x04 | — |
| `EPD_SELECT_E6_7_09_1600_1200` | E6 7.09" 双面板 | 1200×1600 | 0x05 | `hal_epd_709.c` |
| `EPD_SELECT_E6_3_98_768_552` | E6 3.98"（SE0398） | 768×552 | 0x07 | `hal_epd_398.c` |
| `EPD_SELECT_E4_3_98_768_552` | E4 3.98"（JD79665AA，四色） | 768×552 | 0x08 | `hal_epd_398e4.c` |

> 切换硬件版本 = 改 `sys_cfg.h` 机型宏（+ 对应 `sdkconfig`）+ 改 `hal_epd.h` 屏幕宏。`EPD_PANEL_ID` 随屏幕返回给连接端（BLE `0x42`），用于客户端匹配屏幕。

## FrameFilm Still（`FRAMEFILM_STILL`）

`firmware/frame_film/` 的第四个机型（`.\build.ps1 still` / 预设 `still`，`sdkconfig_still`，16MB Flash + Octal PSRAM），与 Max 并存、不是替代关系。

| 项 | 固定值 |
|---|---|
| BLE 设备名 / 厂商名 | `FRAMEFILMSTILL-<后缀>`（前缀 15B，后缀上限 14B，默认完整 BLE MAC 12 字符可放）/ `FRAMEFILMSTILL` |
| 屏幕 | 固定 E6 7.09" **1200×1600** 双面板（面板 ID `0x05`），驱动 `hal_epd_709.c`（与 Max 共用驱动源码，引脚由 `hal_epd.h` 的 `FRAMEFILM_STILL` 分支给出） |
| 屏幕接口（U8 10pin FPC） | SCL48 / MOSI47 / MISO10（网络 EPD_BAK）/ RST_N12 / BUSY_N11（低=忙）/ CSB_M=EPD_CS14（主面板）/ CSB_S=EPD_CS2 21（从面板）；DC/X13 屏端未使用、不驱动；4 线 SPI 沿用 8-bit command 相位（与 Max 同，不用 D/C），面板电源走 3V3_C（无独立 LOAD_SW） |
| 外设供电 | 3V3CTRL = GPIO9（高 = SGM2576 使能 3V3_C，给 EPD/TF/音频供电；`hal_pwr` 上电即拉高，休眠前拉低） |
| 输入 | 单按键 KEY = GPIO4（低有效，兼 ext0 唤醒脚）；`hal_button.c` 复用 Pro/Max 按键实现，只建确认键：单击 → `INPUT_PRESS_SHORT`（`service_film.c` 中 Still 映射为翻到下一张），长按 → `INPUT_PRESS_LONG`（休眠）；无 UP/DOWN 来源 |
| 唤醒 | GPIO4 低电平 |
| RGB LED | WS2812 单颗，GPIO5 |
| 电池 | ADC GPIO6（ADC1_CH5）+ 采样使能 ADC_CTRL GPIO7（高 = Q3 导通）；分压 20K/10K，沿用 `*3.06` 系数 |
| TF 卡 | 4-bit SDMMC：CLK40 / CMD41 / D0 39 / D1 38 / D2 2 / D3 42，**无检测脚**（与 STD/Pro 同引脚） |
| 下载 / USB | USB-C + CH343P（UART0 GPIO43/44）；原生 USB GPIO19/20（固件暂未用） |
| 音频 | U6 10pin FPC，AUDIO1~7 = GPIO1/15/16/17/18/8/45（固件暂未用，GPIO45 不能当 TF 检测脚） |

- 网表：`hardware/model/FrameFilmCommon/` 的 `pinmap.csv` 与 `Netlist_Common_2026-12-29`（ESP32 引脚逐脚一致）
- 固件侧已落地：`sys_cfg.h`（机型宏/设备名）、`hal_epd.h`（屏幕与引脚）、`hal_epd_709.c`（仅 MISO/LOAD_SW 存在性条件编译；Max/Still 都走 8-bit command 相位，DC 不用）、`hal_pwr.c`（GPIO9 外设供电 / GPIO4 唤醒）、`hal_bat.c`（ADC1_CH5 / GPIO7）、`hal_led.c`（GPIO5 单颗）、`hal_button.c`（单键）、`hal_sd.c`、`sys_hw.c`（`still-n16r8`）、`service_monitor.c`（自动唤醒休眠 80s）、`CMakePresets.json` / `build.ps1` / `CMakeLists.txt`
- 客户端：ForFilm 已支持 Still（名称/面板识别、串口烧录、BLE OTA 与屏幕旋转 180° 设置）；小程序 / App 的 BLE 广播名识别与面板匹配仍按经典三机型处理，接入 Still 前需补 `FRAMEFILMSTILL` 识别

## FrameFilm Ark / Ink（通行证版 / 墨水屏冰箱贴，单机型）

`firmware/frame_film_ark/` 是从 `frame_film` 分叉的**单机型**固件，也是 **app 框架 / UI 层的主线**。无 `FRAMEFILM_STD/PRO/MAX` 机型宏、无 `EPD_SELECT_E6_*` 屏幕选择宏，硬件规格按编译期常量写死。同一工程在编译期用 `CONFIG_FILM_UI_CLASSIC` / `CONFIG_FILM_UI_INK` 切换两套 UI 皮肤：**Ark 通行证版**与 **Ink 墨水屏冰箱贴**，两者硬件相同、共用 app 框架与 BLE app 通道。

| 项 | Ark（经典通行证 UI） | Ink（墨水屏冰箱贴 UI） |
|---|---|---|
| 工程名 / 产物 | `frame_film_ark` | `frame_film_ink` |
| BLE 设备名 / 厂商名 | `FRAMEFILMARK-<后缀>`（默认完整 BLE MAC；0x54/0x55 查询/修改）/ `FRAMEFILMARK` | `FRAMEFILMINK-<后缀>` / `FRAMEFILMINK` |
| Model / 固件版本 | `M1.0` / `3.2.5` | `INK1.0` / `1.0.0` |
| UI 皮肤 | `CONFIG_FILM_UI_CLASSIC`；页面 `film_app/pages/app_*.c` | `CONFIG_FILM_UI_INK`；专属页面 `film_app/pages/ink/app_{boot,menu,sleep,clock}.c` |

硬件与公共项（两套 UI 相同）：

| 项 | 固定值 |
|---|---|
| 屏幕 | E6 3.70" **720×480**，面板 ID `0x02`，驱动 `hal_epd_370.c`；支持 8bpp ColorFast/ColorQual（46/55 色索引色） |
| 输入 | 三按键：上 GPIO6 / 下 GPIO4 / 确认 GPIO5（**低有效**）；n16r8 NFC 版为四键（多一个 GPIO18 返回键） |
| LED / 电池 / SD | 有 WS2812（白=未连接、绿=已连、红=低电，呼吸）、有电池检测、SD 有检测脚（当前板载 SDNAND 模式，`hal_sd.c` 的 `SD_USE_SDNAND=1`） |
| 唤醒脚 | GPIO5（低电平）；n16r8 NFC 机型支持贴卡唤醒 |
| Flash / PSRAM | 默认 4MB / Quad SPI；N16R8 变体 16MB / Octal；**n16r8 才编译 NFC（`CONFIG_ARK_HAS_NFC`）** |
| sdkconfig | 四套：`sdkconfig_{ink,ark}_{n4r2,n16r8}`（UI 皮肤 × Flash/PSRAM 变体），用 `build.ps1 <ink|ark> <n4r2|n16r8>` 或 CMakePresets 切换；不传参默认 `ink n4r2` |

- **已删除**（相对 `frame_film`）：其余屏幕驱动 `hal_epd_{360,364,368,709}.c`、STD 专用的 `hal_encoder.c`（无旋转编码器）、`sdkconfig_{std,pro,max}` 与 `sdkconfig.old`
- 输入仍走 `film_hal` 的按键实现（`hal_input.h` 抽象 + iot_button）；`FRAMEFILM_*` 宏在 ark 里**不存在**，不要往这边带机型分支
- 组件比 `frame_film` **多 `film_ui`（LVGL UI 层）与 `film_app`（app 层）**——app 框架只在这里；`film_sys` / `film_hal` / `film_service` 三层与 `frame_film` 同构（少了编码器与其余屏驱动）。跨端常量改动两边都要落
- **内容 app**（`film_app/apps/<name>/`）：图片、模板、时钟、动图、通行证（两变体）；卡包 `wallet`、拓麻歌子 `tamago`、喔Ink `woink`（**仅 n16r8**）；Game Boy `gb`（`CONFIG_ARK_HAS_GB`，两变体可编）
- **Ink 皮肤**：8bpp ColorFast 假彩色 UI——彩底只用 55 色色板纯色（不抖动），黄卡（索引 63）是 mono 差分活区；主题/绘制在 `film_ui/inc/ui_theme.h`、`src/{ui_theme.c,ui_draw8.c,ui_bg.c,ui_ink_text.c,ui_ink_defaults.c}`，图标由 `tools/ui-assets/gen_ink_icons.py` 生成。Ink 不启用 Ark 的明日方舟网页主题，对外名称统一为「墨水屏冰箱贴」
- **Game Boy 模拟器（`CONFIG_ARK_HAS_GB`）不跟 NFC 走**：两变体都编（原先挂在 `ARK_HAS_NFC` 下）。两处按变体切：`app_gb.c` 的 `gb_pg_font_name()`（n16r8 用 `ui_font_wallet_name`，n4r2 装不下第二份中文字库，退 `lv_font_unscii_16`，中文 ROM 名显示空白）与 `CONFIG_ARK_GB_ROM_MAX_KB`（2MB/4MB PSRAM → 1536/4096KB）。GB 界面自己的中文文案进 n4r2 字库，靠 `gen_fonts.py` 的 `NFC_ONLY_APPS` 里**不含 `gb`**
- **字库按 UI × 变体拆分**：`tools/ark-font/gen_fonts.py` 一次生成 Ark 与 Ink 两套（`ui_fonts_{body,title}_{ink,ink_nfc,nfc}.c`，`film_ui/CMakeLists.txt` 按当前配置只取一套）；Ink 用自带显示字体 `assets/fonts/faceted-silken.ttf`（缺字回退思源黑体），Ark 用思源黑体。`NFC_ONLY_APPS = {"wallet","tamago","woink"}` 的字只进 n16r8

## Dock 底座（独立固件）

`firmware/frame_film_dock/` 是**独立于三机型**的固件：屏幕固定 E6 3.64" **760×568**（面板 ID `0x06`），不再有 STD/PRO/MAX 分支。

比冰箱贴多出 USB 设备能力，插到电脑后是**复合设备**：USB 声卡(UAC) + HID 键盘 + CDC 虚拟串口。

- VID/PID：`0x303A` / `0x8000`（Windows 上会枚举出一个 COM 口）
- **USB 与 BLE 共用同一套命令解析**：`components/film_service/src/service_cmd.c`（帧格式、通道号与冰箱贴完全一致），两条链路只是收发适配层（`service_ble.c` / `service_usb.c`），新增命令只需改 `service_cmd.c`
- 新增命令：`0x43` 按键键值设置、`0x44` 按键键值查询（**仅 dock 有**；冰箱贴固件不使用这两个号，其 app 通道为 `0x45~0x4C`、另有 `0x4D` 时间同步与 `0x4E` 远程按键注入，dock 新增命令从 `0x45` 之后顺延且勿占用冰箱贴已用号）
- dock 的按键不操作本机，而是作为 **PC 键盘**：单击/双击/长按 → 按 `g_service_param.key` 发送 HID 键值（见 `service_monitor.c`）

> 给 dock 的 BLE 命令要同时考虑 USB 链路：回包按来源链路原路返回，传输状态机带链路归属校验。

### USB 上传图片到 Dock

用户要「把图片传到 dock / 通过 USB 上传到 dock」时，**直接用现成工具**，不要自己拼串口帧或重写图片转换：

```bash
# 上传一张图片（自动找串口 → 握手确认 → 转换 → 上传 → 回读校验）
python tools/framefilm-dock-upload/scripts/dock_upload.py photo.jpg

# 列出 / 校验设备上已有的 film 文件
python tools/framefilm-dock-upload/scripts/dock_upload.py --list
```

- 完整参数与排查表：`tools/framefilm-dock-upload/SKILL.md`
- 依赖 `pyserial` + `Pillow`；图片转换复用 `server/filmhub/backend/app/services/film_convert.py`，保证与 `tools/ForFilm` / 服务端出图一致
- **只适用 dock**：冰箱贴没有 USB 串口，仍走 `tools/ForFilm` 网页蓝牙

## FrameFilmInfo（信息屏基础工程，单机型）

`firmware/frame_film_info/` 是从 `frame_film` 移植的**信息屏基础工程**，面向 FrameFilmCommon 通用主板（硬件说明与引脚表：`hardware/model/FrameFilmCommon/README.md` + `pinmap.csv`）。没有 app 框架 / UI 层，也没有机型与屏幕选择宏，硬件规格按编译期常量写死。

| 项 | 固定值 |
|---|---|
| 主控 | ESP32-S3-WROOM-1-N16R8（16MB Flash / 8MB Octal PSRAM） |
| 屏幕 | GDEM075T41WT 7.5" **800×480 黑白 1bpp**，面板 ID `0x09`，驱动 `hal_epd_750.c` |
| 屏幕接口 | U8 单面板 4 线 SPI：SCK48 / MOSI47 / CS14 / DC13 / RST12 / BUSY11（**低=忙**） |
| 输入 | 单按键 GPIO4（低有效）：单击=下一页、双击=上一页、长按=强制同步；EXT0 低电平唤醒 |
| LED / 电池 / SD | WS2812 GPIO5（1 颗）/ ADC GPIO6 + 采样使能 GPIO7 / 4-bit SDMMC 无检测脚（SD 仅作缓存/素材/日志） |
| 外设电源 | GPIO9（3V3CTRL，高=给 EPD/TF/音频上电） |
| 音频 / 原生 USB | U6 7 路 GPIO（`AUDIO1~7`）/ GPIO19、GPIO20（U3）；固件暂未使用 |
| sdkconfig | `sdkconfig`（16MB/Octal + `partitions_16mb.csv`） |

- 屏幕驱动移植自厂商 Arduino 工程 `E:\GDEM075T41WT_Arduino`（`Display_EPD_W21.cpp`），改为 ESP-IDF `spi_master` 半双工 + GPIO 手动 CS/DC
- 业务为**纯 SSR 薄客户端**：`service_screen` 拉取 FFSP 屏幕包 → CRC 校验 → 上屏；**不再使用 `.film` / `service_file` / `service_film`**
- 驱动保留 raw mono 全刷、差分、窗口局部刷新和基线恢复（`hal_epd_display_mono*` / `hal_epd_partial_update` / `hal_epd_restore_baseline`）
- SD 保留初始化，但只做离线页/最后一帧/动画帧/日志的可选缓存；挂载失败不阻塞 SSR，且**禁止自动格式化**
- BLE `0x00~0x08` 文件传图在本固件禁用；保留配网（0x30~0x38）、屏幕参数（0x42）、OTA（0x10~0x13）与控制命令

## FrameFilm C3（实验性，独立工程）

`firmware/frame_film_c3/` 是独立目标（不复用三机型配置、不改 `frame_film`）：复用经典固件的 BLE / OTA / 参数 / 文件显示调度 / 休眠与 JD79665AA 行式驱动，只替换 C3 的 HAL 与文件存储。细节与能力边界见 `firmware/frame_film_c3/README.md`。

| 项 | 固定值 |
|---|---|
| BLE 设备名 | `FRAMEFILMC3` |
| 主控 | ESP32-C3，4MB Flash，**无 PSRAM、无 TF 卡** |
| 屏幕 | JD79665AA 3.98" 768×552 四色（黑/白/黄/红），面板 ID `0x08` |
| 默认引脚 | MOSI 3 / SCK 4 / CS 5 / DC 6 / RST 7 / BUSY 10（低有效），menuconfig 可改 |
| 存储 | 只保存最后一幅单帧 v1 `.film`（32B 头 + 211968B = 212000B），Flash 双 bank + NVS 指针；错误/不完整上传不替换旧图 |
| 构建 | `cd firmware/frame_film_c3 && idf.py build`（Windows ESP-IDF 5.3.1 已验证；**未进 CI、未实屏验收**） |

- 裸开发板不假定有 RGB LED / 按键 / 电池分压 / 电源保持：电量回 255（未知），LED / 按键 API 空实现
- Wi-Fi 默认关闭（上游下载路径依赖 PSRAM，当前不能视为已支持）；动画、Ark app / 遥控、Dock USB/HID 均不支持
- 主机测试：`powershell -NoProfile -ExecutionPolicy Bypass -File tests/run_host_tests.ps1`（直接编译 `service_file_c3.c`）

## blu-ink（独立板级固件）

`firmware/blu_ink/` 复用经典 `frame_film` 的 `film_service` / `film_sys` 源码与 3.70" 驱动 `hal_epd_370.c`，只替换板级 HAL。它通过 `components/film_hal/inc/bluink_board.h` 预占 `__SYS_CFG_H__`、`hal_epd_bluink.h` 预占 `__HAL_EPD_H__` 来替代三机型配置与屏幕选择（CMake `-include` 强制包含），经典固件源码零改动。

| 项 | 固定值 |
|---|---|
| BLE 设备名 / 厂商名 | `FRAMEFILMBLUINK`（默认名带 MAC 后缀；后缀上限 13B） |
| Model / 固件版本 | `BLU-INK` / `0.1.5` |
| 主控 | ESP32-S3FH4R2（4MB Flash + 2MB Quad PSRAM） |
| 屏幕 | E6 3.70" 720×480，面板 ID `0x02`；EPD SCK12 / MOSI13 / CS11 / DC10 / RST9 / BUSY8 |
| 存储 | 外挂 W25Q64（8MB SPI NOR，SPI3：SCK14 / MOSI15 / MISO16 / CS17）以 FAT+WL 挂到 `/sdcard`，替代 TF 卡 |
| 输入 / 唤醒 | 单键 GPIO0（单击=下一张，长按只打日志）；GPIO0 低电平唤醒（**strapping 脚，按住上电会进下载模式**） |
| 电池 / LED | ADC1_CH3 GPIO4，分压 100k/200k（×1.5）；无 WS2812（LED 接口空实现）；无外设供电管脚 |
| 构建 / CI | `cd firmware/blu_ink && idf.py build`；`.github/workflows/bluink-builds.yml` |

## 架构约束

### 分层依赖（单向，不可逆）

```
film_service → film_hal → film_sys → ESP-IDF
  (服务层)     (硬件层)   (系统层)
```

### GPIO 引脚表（仅 `frame_film` 机型差异）

| 外设 | STD（基础版） | Pro 版 | Max 版 | Still 版 |
|------|--------------|--------|--------|----------|
| EPD | SCK48 / MOSI47, CS14/DC13/RST12/BUSY11 (SPI2 四线) | ←同 | SCK9 / SDIN41 / SDIO40, CS0=18/CS1=17/RST6/BUSY7 (双CS无DC), LOAD_SW45 | SCK48 / MOSI47 / MISO10(EPD_BAK), RST12/BUSY11, CSB_M=14 / CSB_S=21（双CS无DC，DC13 未用，无LOAD_SW） |
| TF卡 | CLK40 / CMD41 / D0-3=39/38/2/42, DET45 | ←同 | CLK8 / CMD3 / D0-3=5/4/16/15, 无检测 | CLK40 / CMD41 / D0-3=39/38/2/42, 无检测 |
| 输入 | 编码器 A6/B4/按键5 | 按键 上4/下6/确认5（低有效） | 按键 上12/下14/确认13（高有效） | 单按键 KEY4（低有效） |
| 唤醒 | GPIO5（低电平） | ←同 | GPIO13（高电平） | GPIO4（低电平） |
| RGB LED | GPIO17 (WS2812) | ←同 | 无 | GPIO5 (WS2812，1 颗) |
| 电池 | ADC使能8 / ADC_CH0 1 | ←同 | 无电池检测 | ADC使能7 / ADC_CH5 6 |
| 外设供电 | GPIO21 | ←同 | 无 | GPIO9 (3V3_C) |

### 跨端一致性（必须）

修改以下共享协议或编码时，检查并同步**实际受影响的固件与客户端**；Ark / Ink 专有命令不要因此移植到经典固件，Dock 的共用协议变更也需检查其 BLE/USB 解析。

| 内容 | C 固件 | 小程序 | Web / App |
|------|--------|--------|-----|
| BLE 命令常量 | 各目标固件的 `service_ble.h`；Dock 查 `service_cmd.h` / `service_cmd.c` | `ble-utils.js` | `ForFilm/js/{bluetooth,frame,utils}.js` + Flutter `app/flutter_app/lib/` |
| film 颜色编码 | 各目标固件的 `hal_epd.h` 与对应解码实现 | `film-utils.js` | `ForFilm/js/convert.js` + Flutter `frame_lut.dart` |

### 关键常量

- 数据包大小：小程序优先用实际协商 MTU（数据包 = MTU-7，上限 244）；Web 无法读 MTU，按平台 Apple 178B / 其他 240B；协议 LEN 为 1 字节，单包数据上限 251B
- Web 传图在特征支持 `writeWithoutResponse` 时走无响应写，每 16 包发一次 0x42 当 ACK 屏障；小程序数据包**显式传 `writeType: 'writeNoResponse'`**（微信默认值是「iOS 用带响应写、Android 用无响应写」，不显式指定 iPhone 传图会掉回 40s 级），窗口化发送 + 每 16 包一次 0x42 屏障对齐“设备已处理”，最后屏障完成才置 100%；特征不支持（10007）自动退回带响应写
- `BLE_CMD_HEAD = 0x55`（帧头）
- v1 单帧 film 文件大小 = **32B 头 + (宽×高/2) 像素**（标准版 600×400 为 120032 字节）；v2 与多帧按 `Format` / `FrameCount` 计算，见 `docs/film/film.md`
- SD 卡文件名编码：所有固件 `sdkconfig` 必须用 `CONFIG_FATFS_API_ENCODING_UTF_8=y`（配 `CONFIG_FATFS_MAX_LFN=64`），**不要改回 `ANSI_OEM` / `CODEPAGE_936`** —— API 传的是 UTF-8，按 CP936 双字节解析会在 GBK 码表空洞处返回 `FR_INVALID_NAME`，日文/韩文及部分中文文件名会传完但不落盘
- 6 色编码：黑 0x00 | 白 0x11 | 绿 0x66 | 蓝 0x55 | 红 0x33 | 黄 0x22；JD79665AA（0x08）为四色（黑/白/黄/红，忽略蓝/绿）
- 8bpp 索引色（ColorFast 55 色 / ColorQual 46 色）只在 3.70" 720×480 屏（面板 `0x02`）且仅 `frame_film_ark`（Ark / Ink）支持；其余固件按 v1 4bpp 解
- 机型身份看 BLE 广播名前缀（`FRAMEFILM` / `FRAMEFILMPRO` / `FRAMEFILMMAX` / `FRAMEFILMARK` / `FRAMEFILMINK` / `FRAMEFILMBLUINK` / `FRAMEFILMC3` / `FRAMEFILMDOCK` / `FRAMEFILMINFO`）；能力看 `0x59` 能力位，固件家族看 `0x56` 回包的 `project`（`frame_film_ark` / `frame_film_ink` / `frame_film`）
- 新增 BLE 命令先查下方命令表与协议文档；`0x3E` 起已有已分配通道，不是空闲范围

## 命名约定

| | C 固件 | 小程序 JS |
|---|---|---|
| 文件/函数 | `snake_case` | `camelCase` (文件 `kebab-case`) |
| 全局变量 | `g_` 前缀 | — |
| 宏/枚举 | `UPPER_CASE` | `UPPER_CASE` (常量) |
| 类型 | `PascalCase_t` | — |
| 头保护 | `__NAME_H__` | — |

## 关键文件

> **路径口径**：下表按实际所属固件列出入口。各固件工程各有 `film_sys` / `film_hal` / `film_service`（`frame_film_c3` 与 `blu_ink` 复用经典 `frame_film` 源码、只换板级/存储）；`film_app` / `film_ui` 及 app 通道只在 `frame_film_ark`（Ark 与 Ink 两套 UI），机型/屏幕选择宏只在经典固件。共享协议与常量变更同步实际受影响的实现。

| 要改什么 | 核心文件 |
|---|---|
| 机型/硬件规格配置 | `firmware/frame_film/components/film_sys/inc/sys_cfg.h` + `firmware/frame_film/sdkconfig_{std,pro,pro_n16r8,max,still}` + `CMakePresets.json` / `build.ps1`（`FRAMEFILM_MODEL`） |
| 屏幕选择 | `firmware/frame_film/components/film_hal/inc/hal_epd.h`（`EPD_SELECT_E6_*` 宏） |
| BLE 协议 | `firmware/frame_film/components/film_service/inc/service_ble.h`（经典）/ `firmware/frame_film_ark/components/film_service/inc/service_ble.h`（Ark / Ink 全量通道） |
| 蓝牙遥控（0x4E 按键注入） | `firmware/frame_film_ark/components/film_service/src/service_ble.c`（发布）+ `film_app/core/app_manager.c`（`ble_key_to_press` 映射投递） |
| 时间同步（0x4D） | `firmware/frame_film_ark/components/film_service/src/service_time.c` + `service_param.h`（`tz_min`） |
| 实时日志（0x5E / 0x5F） | `firmware/frame_film_ark/components/film_service/src/service_log.c`（以及经典固件同名文件） |
| 校验式 BLE OTA（0x6A~0x6E）/ 设备在线升级 | `firmware/frame_film_ark/components/film_service/src/{service_ota.c,service_update.c}` |
| 全局事件总线 | `firmware/frame_film/components/film_sys/inc/sys_event.h` |
| EPD 驱动 | `firmware/frame_film/components/film_hal/src/hal_epd_{360,364,368,370,398,398e4,709}.c`；Ark / Ink 固定 `hal_epd_370.c`；Info 为 `frame_film_info/.../hal_epd_750.c` |
| film 播放 | `firmware/frame_film/components/film_service/src/service_film.c` |
| 固件入口 | `firmware/frame_film/main/main.c` |
| 小程序 BLE | `tools/wechart/miniprogram/utils/ble-utils.js` |
| Web 连接（BLE/USB）/ 设备识别与能力判定 | `tools/ForFilm/js/{bluetooth,usb,serial-flash}.js` + `utils.js`（`DEVICE_CONFIGS`：Ark / Ink / C3 / blu-ink / Dock / 经典三机型；`is8bppAvailable()`） |
| blu-ink 板级配置（替代三机型与屏幕宏） | `firmware/blu_ink/components/film_hal/inc/{bluink_board.h,hal_epd_bluink.h}` + `src/{bluink_hal.c,bluink_storage.c}`（W25Q64 → `/sdcard`） |
| FrameFilm C3 工程（板级 / Flash 存储） | `firmware/frame_film_c3/components/film_service/src/service_file_c3.c` + `firmware/frame_film_c3/README.md` |
| Dock 固件配置 | `firmware/frame_film_dock/components/film_sys/inc/sys_cfg.h` |
| Dock 命令解析（BLE/USB 共用） | `firmware/frame_film_dock/components/film_service/src/service_cmd.c` |
| Dock USB 描述符/CDC | `firmware/frame_film_dock/components/film_hal/src/hal_usb.c` |
| Dock USB 传图工具 | `tools/framefilm-dock-upload/scripts/dock_upload.py` |
| Info 硬件说明 / 引脚表 | `hardware/model/FrameFilmCommon/README.md` + `pinmap.csv` |
| Info 屏幕驱动（GDEM075T41WT 800×480 1bpp） | `firmware/frame_film_info/components/film_hal/src/hal_epd_750.c` |
| Info 工程配置（单机型固定） | `firmware/frame_film_info/components/film_sys/inc/sys_cfg.h` |
| Info 屏幕薄客户端（拉取/校验/上屏） | `firmware/frame_film_info/components/film_service/src/service_screen.c` |
| Info FFSP 屏幕包解析 | `firmware/frame_film_info/components/film_service/src/screen_pkg.c` |
| Info SD 缓存（最后一帧/离线页） | `firmware/frame_film_info/components/film_service/src/storage_cache.c` |
| UI 层框架（LVGL 宿主/页面生命周期） | `firmware/frame_film_ark/components/film_ui/src/ui_core.c` |
| UI 层开关与显示链路 | `firmware/frame_film_ark/components/film_ui/inc/{ui_conf.h,ui_ops.h}` + `src/ui_display.c` |
| 开机画面 / 主菜单 / 系统设置（框架页面，Ark 皮肤） | `firmware/frame_film_ark/components/film_app/pages/app_{boot,menu,settings}.c` |
| Ink 皮肤框架页面（开机 / 主菜单 / 休眠卡 / 时钟） | `firmware/frame_film_ark/components/film_app/pages/ink/app_{boot,menu,sleep,clock}.c` |
| Ink 主题色板与 8bpp 绘制 | `firmware/frame_film_ark/components/film_ui/inc/ui_theme.h` + `src/{ui_theme.c,ui_draw8.c,ui_bg.c,ui_ink_text.c,ui_ink_defaults.c}` + `tools/ui-assets/gen_ink_icons.py` |
| 时钟页主读数数字字库（60px，自备） | `firmware/frame_film_ark/components/film_app/apps/clock/font_clock_hero.c` + `tools/clock-font/gen_clock_font.py` |
| 休眠卡 + 入睡流程（主菜单长按） | `firmware/frame_film_ark/components/film_app/pages/app_sleep.c`（Ark）/ `pages/ink/app_sleep.c`（Ink，`SP_DRAW_WAIT_MS=6500`） |
| 手动休眠入口 / 占屏门闸 | `firmware/frame_film_ark/components/film_app/core/app_manager.c`（`app_manager_sleep_show` + `m_sleep_page`） |
| 进低功耗（deinit + deep sleep） | `firmware/frame_film_ark/components/film_service/src/service_monitor.c`（`service_monitor_request_sleep`） |
| UI 页公共外壳（状态栏 + 居中时间 + 提示行 + 周期 tick） | `firmware/frame_film_ark/components/film_app/core/app_shell.{h,c}` |
| 开机行为参数（BOOT PAGE / START APP） | `firmware/frame_film_ark/components/film_app/core/app_boot_cfg.{h,c}`（持久化在 `service_param` 的 `app7` 槽位） |
| 内容 app（图片 / 模板 / 时钟 / 动图 / 通行证；卡包 / 拓麻歌子 / 喔Ink 仅 n16r8） | `firmware/frame_film_ark/components/film_app/apps/<name>/app_<name>.{h,c}`（一个 app 一个文件夹：`image` `template` `clock` `animation` `pass` `wallet` `tamago` `woink` `gb`） |
| NFC 卡包 / 喔Ink 相关 HAL | `firmware/frame_film_ark/components/film_hal/src/{hal_nfc.c,hal_nfc_epd.c}`（ST25R3916，n16r8） |
| 截图（返回键双击，存 `/sdcard/screenshot/shot_*.film`） | `firmware/frame_film_ark/components/film_app/core/app_screenshot.c` |
| GB 模拟器 app（`CONFIG_ARK_HAS_GB`，**两变体均可**；UI 层列表页 + 游戏期间直绘） | `firmware/frame_film_ark/components/film_app/apps/gb/app_gb.c`（内核 `third_party/peanut_gb.h`；列表页走 `app_shell`/`ui_font_*`，开始游戏后 `ui_core_pause()` 让出面板给 mono 快刷。文件名按变体换字体：n16r8 用 `ui_font_wallet_name`，n4r2 用 `lv_font_unscii_16`，见 `gb_pg_font_name()`；ROM 上限由 `CONFIG_ARK_GB_ROM_MAX_KB` 定） |
| 游戏手柄输入状态桥（BLE 0x75 → app 轮询） | `firmware/frame_film_ark/components/film_service/src/service_gamepad.c` |
| GB 游戏上传（ForFilm，写 /sdcard/gb） | `tools/ForFilm/js/bluetooth.js`（`handleGbRomUpload` → `transferFilmFile("gb/xxx.gb")`） |
| GB 测试 ROM 与参考画面（不含商业 ROM，ROM 文件不入库） | `tools/gb-test-roms/README.md` + `preview/` |
| Ark / Ink 皮肤与硬件变体切换（`<ui> <variant>`） | `firmware/frame_film_ark/build.ps1` + `CMakePresets.json`（VS Code `ESP-IDF: 选择项目配置`）；UI 开关 `CONFIG_FILM_UI_INK` / `CONFIG_FILM_UI_CLASSIC` |
| SD 可替换图标（FFUI 容器） | `firmware/frame_film_ark/components/film_ui/src/ui_assets.c` + `tools/ui-assets/gen_ui_assets.py` |
| 中文字库（Ark / Ink 两套） | `tools/ark-font/gen_fonts.py`（+ `gen_ink_text.py`；字体 `assets/fonts/`） |
| CI 构建与发布（Ark/Ink、经典 Pro、blu-ink、ForFilm Pages） | `.github/workflows/{ark-builds,frame-film-builds,bluink-builds,forfilm-pages}.yml` + `tools/ci/` |
| 协议文档 | `docs/blecmd/blecmd_protocol.md` |

## 常见陷阱（不要做）

> 以下条目多来自分叉前 frame_film 的经验；`frame_film_ark`（Ark 与 Ink 两套 UI）同样适用，但**凡涉及 app 层 / UI 层（`film_app` / `film_ui`）的条目只适用 `frame_film_ark`** —— `frame_film` 没有 app 框架（无 UI 页、无 app 切换、无 app 通道命令），例如任务线程模型、休眠卡、开机行为、遥控、`film_app` 目录分层这些条目对它都不适用。凡提到 STD/PRO/MAX 分支的地方，在 `frame_film_ark` 里只有按键这一套（上6/下4/确认5，低有效；n16r8 多 GPIO18 返回键），也没有编码器。

1. **不要只在 service 层调 esp_wifi_init 等 ESP-IDF driver** — 必须通过 HAL
2. **不要只改一个机型的宏分支** — 机型差异代码需覆盖 `FRAMEFILM_STD/PRO/MAX/STILL`（EPD 驱动、输入设备、SD 等按宏隔离）。**此条仅 `frame_film` 适用**：`frame_film_ark` 是刻意的单机型设计，不要往它里面引入机型宏或 `#if` 分支
3. **不要改 BLE 命令值** — 值一旦定义就固定，新增命令先核对协议表，避免复用已分配通道
4. **不要假设字符串编码** — 普通 BLE 字符串为 ASCII + `\0`；Ark 设备名称 0x54/0x55 为 UTF-8 + `\0`，具体以协议文档为准
5. **不要忘记更新 blecmd_protocol.md** — 协议文档必须与实际实现一致
6. **不要在 service 层直接操作 GPIO** — 所有硬件操作走 film_hal
7. **不要机型宏与 sdkconfig 不匹配** — 编译前确认 `sys_cfg.h` 机型宏与 `sdkconfig_{std,pro,max,still}` 对应一致（**仅 `frame_film`**；`frame_film_ark` 无机型宏，只有 n4r2 / n16r8 两个硬件变体配置，见 `build.ps1`）
8. **不要给 dock 随便加 USB IN 端点** — ESP32-S3 的 IN 端点上限是 5（含 EP0），dock 已用满：HID + 音频 mic + 音频反馈 + CDC 数据。新增 USB 功能前必须先释放等量 IN 端点（CDC 的「通知端点」就是因此省掉的）
9. **不要按"机型"猜 `0x42` 回包长度** — 各固件现在**统一**返回 `面板ID(1)+宽(2)+高(2)`（LEN=5，见各自 `SCREEN_RESOLUTION_GET` 实现），协议文档 §4.6.1 也是这个格式，客户端按 LEN=5 解析即可。（历史上冰箱贴曾只回 `宽(2)+高(2)`（LEN=4），遇到老固件才需要按 LEN 兜底）
10. **不要在 app_task 里碰 `lv_*`** — LVGL 非线程安全，只在 `ui_task` 上下文调用；要向页面推数据走 `ui_core_post()`（下行）、要回写服务层走 `app_manager_post_ui_msg()`（上行），两者都在 `film_app`/`film_ui` 里
11. **不要在 ui_task 里读写 `g_service_param` / 电池 / WiFi / SD** — 那些没有跨任务保证。设置页只上报 `[行号, 候选下标]`，由 `settings_on_event()` 在 app 任务侧校验、写参数、落盘，再把整页快照回投给页面
12. **不要在唤醒条件还成立的时候进 deep sleep** — ext0 是**电平**触发（`hal_pwr.c`，STD/PRO = GPIO5 低有效、MAX = GPIO13 高有效）。长按是**按住期间**上报的，那一刻唤醒脚必然还满足条件 → 按着断电会当场醒回来（表现为"长按后闪一下就恢复"）。`app_sleep_run()` 入睡前要同时满足两件事，**缺一不可**：① `hal_pwr_wake_condition_met()` 为 false（等手指抬起）——它只会让入睡更晚、不会更早，是叠加项；② 距切页已过 **4s**（`SP_DRAW_WAIT_MS`）——`ui_core_page_enter()` 是异步的，**没有回调能告诉你"第一帧已上屏"**，只能按时间兜。这个值**不要**按"单帧 940ms"去推：上机实测 2s 不够（卡还没刷出来就断电，屏幕停在旧画面/半张卡），换页后第一次上屏的耗时明显大于稳态单帧。**EPD 挂在外设供电轨上，断电即停在半途**。别用按键库自己的状态顶替 ①：PRO/MAX 现在根本没发 press/release 事件，STD 的库虽有 `RE_ET_BTN_RELEASED` 但 HAL 的映射表把它丢了，而 HAL 里那份 `button_pressed` 在长按上报时就被置 false（手指还在键上）
13. **不要把菜单的"长按"与 app 内的"长按"搅在一起** — **长按确认键 = 手动休眠**（全局语义，三机型一致，且不看休眠模式开关）；**双击确认键 = 从 app 退回主菜单**（原长按语义）。睡后画面统一由每个 app 的 `app_entry_t.sleep_face` 声明（`APP_SLEEP_FACE_CARD` 画休眠卡 / `APP_SLEEP_FACE_KEEP` 留当前画面）：主菜单默认画卡（`app_sleep_run(1)`，这帧要留在屏上直到唤醒），图片/动图声明 KEEP，其余 app 默认画卡；app 内长按走 `app_manager_sleep_from_app()` 按声明传 0/1，闲置自动休眠与低电入睡也按同一份声明、由 `APP_SLEEP_STOP_CMD` 在停屏前补画（`app_sleep_present()`）。要改某个 app 睡后表现，只改它自己的 `app_entry_t`，不要动调度器。菜单里双击没有语义（它就是"根"）。双击事件来自 `INPUT_PRESS_DOUBLE`：PRO/MAX 用 iot_button 的 `BUTTON_DOUBLE_CLICK`（库自己会消歧：双击只发 DOUBLE、不发 SINGLE），STD 用 hal_encoder 里的 one-shot 配对窗口补。**窗口值必须明显大于人手的双击间隔（现取 350ms），否则双击会被判成两次单击** —— 这一点在 PRO/MAX 上尤其反直觉：按钮库把 `short_press_time` 同时当作"单击结算窗口"和"双击配对窗口"（`iot_button.c` 的 state 2/3），而项目原来给它的是 50ms（只是个消抖阈值），比手速还短，所以必须先把这个值放开（见 `confirm_cfg`）。代价：确认键的单击下发晚一个窗口（上/下键不认双击，不受影响）
14. **不要让 app 在"进不去"的状态下被切过去** — 图片/动图目录为空时它们的 `on_enter` 只打日志、不绘制，切过去屏幕会停在上一帧，用户会以为已经进到那个 app 了（切换还会先把面板停一次、白闪一帧）。改用 `app_entry_t.enter_block_reason` 预检：返回 NULL 才切，否则放弃切换并把原因经 `APP_UI_MSG_MENU_NOTICE` 显示在主菜单面板下方那块留白里。预检的调用点必须在 `app_do_switch()` 里 `service_file_set_dir_sync()` **之后**（文件列表是异步刷新的，早于它就问不准），也必须在 `app_stop_current()` 之前（那之前的退回是无副作用的，只需把目录还原）
15. **不要在关闭状态下初始化蓝牙** — `service_ble_init()` 与 WiFi 同款：`ble_enable == 0` 直接跳过，不拉协议栈。运行期开关走 `service_ble_apply_enable()`（关 = disconnect + `gatt_server_uninit`；开 = 栈若活着就 `gatt_server_reinit`，只有从未拉起过才整栈 init）。设置页与心跳下发两条路径都用它，别只改参数
16. **不要把"开机行为"塞进 `ServiceParam_Def_t`** — BOOT PAGE / START APP 只描述"上电时 app 层怎么走"，与 service 层无关；改 `ServiceParam_Def_t` 布局会触发**整体重置**，连带清掉 WiFi 配网与时区。已放 app 层保留槽位 `app7`（`SERVICE_PARAM_APP_ID_BOOT_CFG`，见 `app_boot_cfg`），用现成的 app blob 持久化。同理，往 `app_start_t` **尾部追加**时别忘了同步设置页候选表（下标即存盘值）
17. **不要在遥控（0x4E）链路上另写一份按键语义** — 固件把键值经 `ble_key_to_press()` 映射成与 HAL 同构的 `INPUT_PRESS_*` 入队，因此菜单导航/单击确认/双击退回/长按休眠全部自动一致；新增按键功能只改 `app_manager` 那一处，不要在 BLE 层复刻交互。回显只表示"已收到"，开机卡/休眠卡占屏期间按键照本机语义被丢弃；dock 不支持该通道（其按键是 PC 键盘 HID）
18. **不要往 `film_app/` 根目录塞源码** — 分层已定：`inc/`（对外公共头，只有 `app_init.h` + `app_interface.h`）、`core/`（框架核心：调度/初始化/渲染/外壳/开机参数/截图/语言）、`pages/`（框架页面：开机画面/主菜单/系统设置/休眠卡，**系统设置属于框架而不是内容 app**；Ink 皮肤专属页在 `pages/ink/`：开机/主菜单/休眠/时钟）、`apps/<name>/`（内容 app，一个 app 一个文件夹，头文件与源文件同目录）。组件用的是**显式文件列表**（不是 GLOB），新增 `.c` 必须在 `CMakeLists.txt` 的 `srcs` 里登记，新增目录要加进 `INCLUDE_DIRS`，否则静默不编译/找不到头
19. **不要在 `frame_film_ark` 里重新引入机型/屏幕切换** — 该固件刻意收敛为单机型（固定 720×480、三按键），`FRAMEFILM_STD/PRO/MAX` 与全部 `EPD_SELECT_E6_*` 已删除；要多机型请改 `firmware/frame_film/`。UI 只按 `CONFIG_FILM_UI_INK` / `CONFIG_FILM_UI_CLASSIC` 在编译期切 Ark / Ink 两套皮肤，不要用机型宏实现。**裁剪屏幕驱动时务必同时去掉驱动文件里那层 `#if EPD_SELECT_... == 1` 外壳** —— 宏不存在时该条件会静默为假，整个驱动被编译掉，只在链接期报"未定义引用"
20. **不要用 `0x42` 的面板 ID 反推机型** — `0x02`（3.70" 720×480）在 `frame_film` 的 Pro、通行证版 Ark、墨水屏冰箱贴 Ink 与 blu-ink 上是同一块屏，面板参数无法区分机型。客户端机型一律以 **BLE 广播名**为准（`FRAMEFILMARK` → Ark、`FRAMEFILMINK` → Ink、`FRAMEFILMBLUINK` → blu-ink、`FRAMEFILMC3` → C3），面板参数只用来校正尺寸/像素排布，**不要覆盖**由名字判定的机型（见 `tools/ForFilm/js/utils.js` 的 `applyScreenParams`）。注意把「机型身份」与「能力可用性」分开：身份看广播名；**能力看它实际依赖什么** —— 46/55 色（8bpp 索引色 ColorFast/ColorQual）**当前只对 app 框架设备（Ark 与 Ink）开放**（只有 `frame_film_ark` 的 EPD 驱动实现了 8bpp 播放，`frame_film` / blu-ink 收到会按 4bpp 解出乱码；等其移植 film 2.0 后再放开成"仅按屏幕判定"，见 `tools/ForFilm/js/utils.js` 的 `is8bppAvailable()`），而 SZ 增强因需同屏标定、输出 v1 4bpp，按机型（Pro / Ark / Ink）开放
21. **不要在 blu-ink / C3 工程里直接改经典固件源码来适配板子** — blu-ink 通过 `bluink_board.h` 预占 `__SYS_CFG_H__`、`hal_epd_bluink.h` 预占 `__HAL_EPD_H__` 注入板级配置（CMake `-include`），C3 复用经典源码只替换 HAL 与 `service_file_c3.c`、不改 `frame_film/`。改经典固件的共享 `.c` 时要确认这两个工程仍能编译
22. **不要把 Ark 与 Ink 的页面/字库/主题混用** — 两套 UI 同工程编译期二选一（`CONFIG_FILM_UI_INK`）：Ark 页面在 `pages/app_*.c`，Ink 专属页在 `pages/ink/`；字库由 `tools/ark-font/gen_fonts.py` 一次生成两套并由 `film_ui/CMakeLists.txt` 选取当前配置，改文案后必须重跑（`NFC_ONLY_APPS` 控制哪些 app 的标题字只进 n16r8）；n4r2 的 1900K app 分区很紧，多收字会直接 OTA overflow
23. **app 开发不要默认吃内部 RAM**（建议性约束） — 8 KB 以上且不参与 DMA 的数据默认 `heap_caps_malloc(size, MALLOC_CAP_SPIRAM)`。内部 RAM 留给：DMA 描述符与 EPD 发送缓冲（`DMA_ATTR`）、中断与 cache 初始化前的数据、长驻任务栈、每帧万次以上的热点结构。**必须显式写 `MALLOC_CAP_SPIRAM`**：普通 `malloc()` 在内部还有余量时优先给内部，大块不指定 cap 会把内部 RAM 慢慢掏空而 PSRAM 空着，编译期与单次运行都不报错。确需留在内部 RAM 时在注释里写明理由（频率 / DMA / cache 关闭期访问）。分配口径、例外清单与余量查法见 `docs/knowledge/conventions.md` 的「内存分配（内部 RAM 尽量不用）」

## BLE 协议速览

包格式: `0x55 CH LEN DATA[...] SUM`，SUM = 全部字节之和 & 0xFF, Big-Endian

| 分组 | 范围 | 示例 / 适用固件 |
|------|------|------|
| 文件传输 | 0x00-0x08 | START→NAME→LEN（+`0x5A` 表示 zlib 压缩流，需能力位 bit17）→DATA→STOP；`0x06` 列目录、`0x07` 显示 |
| OTA | 0x10-0x13 | 0x10 LEN → 0x11 DATA×N → 0x12 启动 / 0x13 STOP（传统 OTA，各固件） |
| 设备控制 | 0x20-0x2F | 0x20/0x21 已废弃；电量 0x23、休眠 0x25-0x2A、SD 格式化 0x2B、LED 模式 0x2C/0x2D、WiFi 扫描 0x2E/0x2F |
| WiFi | 0x30-0x3D | 配网 0x30-0x3B、下载 0x3C/0x3D |
| 心跳 / 屏幕 | 0x3E-0x42 | 心跳 0x3E-0x41、屏幕参数 0x42（`面板ID(1)+宽(2)+高(2)`） |
| Dock 键盘 | 0x43 / 0x44 | 仅 Dock：HID 键值设置 / 查询 |
| App（通道 1） | 0x45-0x4F | 仅 `frame_film_ark`（Ark / Ink）：参数 0x45-0x4A、切换 0x4B / 查询 0x4C、时间同步 0x4D、遥控按键 0x4E、按文件名播放动画 0x4F |
| Ark / Ink 扩展（通道 2） | 0x50-0x61 | 临时 WiFi 直传 0x50-0x52、通行证资料读取 0x53、设备名称 0x54/0x55、构建信息 0x56、WiFi OTA 0x57/0x58、能力位 0x59、通用 WiFi 文件 0x5A、文件目录 0x5B、SoftAP 0x5C、硬件身份 0x5D、实时日志 0x5E/0x5F、按路径删除/读取 0x60/0x61 |
| 系统设置 | 0x62 / 0x6F | TLV 读写自动休眠时长、LED 亮度/灯效、语言/开机画面/启动应用/截图/NFC/蓝牙等（协议文档 §3.22）；经典固件也实现其中的通用项 |
| NFC 卡包 | 0x63-0x69 | 仅 n16r8：建卡/数据/提交、卡包控制、封面三段（协议文档 §3.19） |
| 校验式 BLE OTA | 0x6A-0x6E | Ark / Ink：BEGIN/DATA/FINISH/APPLY/CANCEL（协议文档 §4.23） |
| 喔Ink 墨水屏 | 0x70-0x74 | 仅 n16r8：BEGIN0x70 / DATA0x71 / COMMIT0x72 / STATUS0x73 / ABORT0x74（直发华为无源四色屏） |
| 游戏手柄 | 0x75 | GAMEPAD_INPUT：DATA=2B 大端位图（1=按下），设备不回包；ForFilm 全屏手柄发、Ark / Ink 的 GB 模拟器消费（service_gamepad，`CONFIG_ARK_HAS_GB` 两变体均可）。bit0~9 = GB 键，**bit10 = 退出游戏**（边沿消费，停模拟器回列表）；备用退出为 L+R 同按 600ms |

> 经典固件 `frame_film`（及复用它的 blu-ink）实现到 `0x42` 的公共通道，另有 `0x54~0x56` 设备名称/构建信息、`0x59` 能力位、`0x5D~0x5F` 硬件身份/实时日志、`0x62/0x6F` 系统设置，**不实现** 0x43/0x44（Dock）与 0x45 起的 app / Ark 扩展通道。

完整命令表: `docs/blecmd/blecmd_protocol.md` 或 `docs/knowledge/ble_commands.md`

## 任务模板

### 新增 BLE 命令
1. 核对协议表中的空闲通道，在目标固件的 `service_ble.h` 定义 `BLE_FILM_TRANS_CH_XXX`；共享命令同步受影响的固件
2. `service_ble.c` 添加 case 处理
3. `ble-utils.js` + `frame.js` 添加同名常量
4. `blecmd_protocol.md` 更新

### 新增 service 子服务
1. `inc/service_xxx.h` + `src/service_xxx.c`
2. `service_init.c` 调用 init
3. 如需 BLE 控制 → `service_ble.c` 添加命令
4. 确认机型差异分支：**仅 `frame_film`**（EPD/输入等用 `FRAMEFILM_*` 宏）；`frame_film_ark` 没有机型宏

### 新增内容 app（film_app/apps/）
1. 建目录 `apps/<name>/`，放 `app_<name>.{h,c}`（头文件与源文件同目录）
2. `CMakeLists.txt` 的 `srcs` 登记 `.c`、`INCLUDE_DIRS` 登记新目录
3. `app_interface.h` 的 `app_id_t` **尾部追加** id（中间插入会让老设备落盘的 id 错位）
4. `core/app_init.c` 注册 `g_app_<name>_entry`（按 `SYS_APP_SWITCH_MODE` 决定是否注册）
5. 菜单入口：`core/app_manager.c` 的 `m_menu_entries[]`（行为表）与 `pages/app_menu.c` 的 `MENU_ITEMS[]`（视觉表）**同序**追加，并同步 `APP_MENU_ENTRY_NUM`；Ink 皮肤另同步 `pages/ink/app_menu.c` 的 `MENU_ITEMS[]`（中英文两份）
   - 仅 n16r8 的 app 在 `core/app_init.c` 用 `SYS_NFC_ENABLE` 包住注册，并在 `tools/ark-font/gen_fonts.py` 的 `NFC_ONLY_APPS` 里登记（否则 n4r2 字库/分区溢出）
6. 需持久化参数 → `service_param.h` 的 `SERVICE_PARAM_APP_ID_*` 取新槽位并同步 `SERVICE_PARAM_APP_NUM`

## 构建命令

```bash
# ── frame_film（四机型：预设或脚本切换机型与硬件规格）──
cd firmware/frame_film
.\build.ps1                          # Pro n4r2（默认）：sdkconfig_pro，4MB/Quad
.\build.ps1 pro n16r8 flash COM15    # Pro n16r8：sdkconfig_pro_n16r8，16MB/Octal
.\build.ps1 std                      # STD：sdkconfig_std，16MB/Octal
.\build.ps1 max                      # Max：sdkconfig_max，16MB/Octal
.\build.ps1 still                    # Still：sdkconfig_still，16MB/Octal
# VS Code：命令面板 → "ESP-IDF: 选择项目配置" → std / pro-n4r2 / pro-n16r8 / max / still
#   对应 CMakePresets.json 的五个预设；机型经 -DFRAMEFILM_MODEL 传入（直接 idf.py build 则取 sys_cfg.h 默认值）
# 屏幕仍在 components/film_hal/inc/hal_epd.h 的对应机型分支内选（EPD_SELECT_* 置 1）

# ── frame_film_ark（通行证版：Ink/Ark 两套 UI × n4r2/n16r8 两种硬件，共四套配置）──
cd firmware/frame_film_ark
.\build.ps1 ink n4r2                      # Ink 墨水屏冰箱贴 UI + n4r2（默认）
.\build.ps1 ink n16r8 flash COM15         # Ink 墨水屏冰箱贴 UI + n16r8
.\build.ps1 ark n4r2                      # Ark 经典 UI + n4r2
.\build.ps1 ark n16r8 flash COM15         # Ark 经典 UI + n16r8

# ── frame_film_dock（底座，单机型，无 build.ps1）──
cd firmware/frame_film_dock
idf.py build flash monitor

# ── frame_film_info（信息屏基础工程，单机型）──
cd firmware/frame_film_info
.\build.ps1                                # 16MB/Octal，sdkconfig + partitions_16mb.csv
.\build.ps1 flash COM15

# ── blu_ink（blu-ink 独立板级固件，无 build.ps1）──
cd firmware/blu_ink
idf.py build flash monitor

# ── frame_film_c3（ESP32-C3 实验工程，无 build.ps1）──
cd firmware/frame_film_c3
idf.py build
```

> `frame_film_dock` / `blu_ink` 各一份 `sdkconfig`；`frame_film_ark` 有四套：`sdkconfig_<ui>_<variant>`（`ui` = `ink`/`ark`，`variant` = `n4r2`/`n16r8`），用 `build.ps1 <ui> <variant>` 或 CMakePresets（`ink-n4r2` / `ink-n16r8` / `ark-n4r2` / `ark-n16r8`）切换，构建目录 `build_<ui>_<variant>`（不传参默认 `ink n4r2`）。UI 皮肤由 `CONFIG_FILM_UI_INK` / `CONFIG_FILM_UI_CLASSIC` 选择，不需要改机型/屏幕宏。
>
> CI：`ark-builds.yml` 构建 Ark / Ink × n4r2 / n16r8 四套固件并发布 `ark-ci-latest` 与正式 Release（含 Flutter APK）；`frame-film-builds.yml` 构建经典 Pro 全屏幕 × 双规格；`bluink-builds.yml` 构建 blu-ink；`forfilm-pages.yml` 部署 ForFilm 与镜像目录。Dock、`frame_film_info`、`frame_film_c3` 不进入 CI。详见 `docs/ci-builds.md`。

## 文档索引

- `docs/blecmd/blecmd_protocol.md` — BLE 协议完整规范
- `docs/ci-builds.md` — CI 构建、发布与签名说明
- `docs/ARK_CHANGELOG.md` — 通行证版（Ark）更新日志
- `docs/film/film.md` — film 文件格式
- `docs/hardware/hardware_spec.md` — 硬件规格 + 启动流程
- `docs/hardware/ark-firmware-variants.md` — N4R2 / N16R8 硬件配置与首次升级流程
- `docs/wifi/wifi_doc.md` — WiFi 功能说明（文档仍标注 Pro 版，待同步）
- `docs/knowledge/` — AI 知识库（`project_overview.md` / `architecture.md` / `conventions.md` / `ble_commands.md` / `app_layer.md` / `app_params.md` / `nfc_wallet.md` / `ui_layer.md`）
- `docs/knowledge/ui_layer.md` — UI 层设计（分层/线程模型/刷新策略/校准清单）
- `docs/filmhub/` — Film-hub 云端相框服务需求与设计；`docs/filmagent/` — 语音交互设计与音频驱动
- `firmware/frame_film_c3/README.md` — C3 实验工程硬件边界与主机测试
- `hardware/model/FrameFilmCommon/README.md` + `pinmap.csv` — FrameFilmCommon 通用主板硬件说明与引脚表
- `tools/ui-mockup/index.html` — 设备端 UI 视觉设计稿（双击可开，零依赖）
- `tools/ui-mockup/wallet.html` — NFC 卡包 App 交互原型（480×720 / 1-bit，含 3/4 键返回差异）
- `tools/ui-assets/gen_ui_assets.py` — UI 图标生成（SD 可替换资源 + 内置默认图）；`gen_ink_icons.py` — Ink 皮肤图标
- `tools/ark-font/gen_fonts.py` — Ark / Ink 两套 UI 字库生成（另见 `tools/ark-font/README.md`）
- `tools/ForFilm/README.md` — ForFilm 连接、能力开放与页面说明
- `tools/framefilm-dock-upload/SKILL.md` — Dock USB 传图工具（用法 / 参数 / 排查表）
