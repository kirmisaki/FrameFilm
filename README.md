# 帧影（FrameFilm）

[中文](README.md) ｜ [English](README.en.md)

<div align="center">

![FrameFilm全家福](assets/pic/framefilm.jpg)

*彩色电子纸显示 × 低功耗 × 多端传输*

[![License](https://img.shields.io/badge/license-GPL--3.0-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-ESP32-green.svg)](https://www.espressif.com/) 

</div>

---

## 项目概述

帧影（FrameFilm）是一套彩色电子纸系列产品及其配套工具。

硬件包括冰箱贴（基础版 / Pro）、墨水屏冰箱贴 Ink、桌面电子相册 Max（基于佳显 ESP32-133C02 开发板）、Still、通行证版 Ark 和墨水屏底座 Dock，以及小萤 FilmReader、通行证 NFC 版等衍生整机；另有 blu-ink 与实验性的 FrameFilm C3 两块独立固件板型，以及面向 FrameFilmCommon 通用主板的信息屏基础工程。各产品均使用电子纸屏幕，可断电保留画面，支持蓝牙、WiFi 或 USB 连接，接收来自手机、网页或云端服务的图片并显示。

"帧影"取"一帧一影，定格时光"之意，英文名 FrameFilm 由"帧"（frame）与"胶片"（film）组成。

配套软件包括设备端 app（图片 / 模板 / 时钟 / 动图 / 通行证，NFC 版另有卡包、拓麻歌子与喔Ink，两变体另有 Game Boy 模拟器）、Web 工具 ForFilm、微信小程序、Flutter 手机 App，以及局域网部署的 Film-hub 云服务。

## 产品线

| 产品 | 固件目录 | 屏幕 | 特点 |
|------|---------|------|------|
| 冰箱贴 基础版 | `firmware/frame_film`（`FRAMEFILM_STD`） | 3.6" 600×400 | 旋转编码器（带按键）、WS2812 灯 |
| 冰箱贴 Pro 版 | `firmware/frame_film`（`FRAMEFILM_PRO`） | 3.68" 792×528 | 三按键、WiFi、无线充电 |
| 冰箱贴 Ink | `firmware/frame_film_ark`（`ink` 配置） | 3.70" 720×480 | 8bpp 彩色界面（彩底 + 黄卡 mono 差分）、蓝牙名 `FRAMEFILMINK` |
| 电子相册 Max 版 | `firmware/frame_film`（`FRAMEFILM_MAX`） | 7.09" 1200×1600 双面板 | 基于佳显 ESP32-133C02 开发板，三按键、无 LED |
| Still | `firmware/frame_film`（`FRAMEFILM_STILL`） | 7.09" 1200×1600 双面板 | FrameFilmCommon 自研主板；单按键、单颗 WS2812、带电池检测 |
| 通行证版 Ark | `firmware/frame_film_ark` | 3.70" 720×480 | 单机型；含 app 框架与 LVGL UI 层 |
| 通行证 NFC 版 | `firmware/frame_film_ark`（n16r8） | 3.70" 720×480 | 衍生整机：ST25R3916 NFC、四按键、卡包 App、贴卡唤醒 |
| 墨水屏底座 Dock | `firmware/frame_film_dock` | 3.64" 760×568 | USB 复合设备：声卡 + HID 键盘 + CDC 串口 |
| 小萤 FilmReader | 衍生整机（FrameFilm 主板 + CrossMux 固件） | 3.97" 800×480 四灰阶 | 黑白墨水屏阅读器；四键、SD 卡、无线充电 |
| Blu-Ink | `firmware/blu_ink`（独立工程，复用经典固件服务层） | 3.70" 720×480 | ESP32-S3FH4R2 板，单键、外挂 W25Q64 存储、无 LED；蓝牙名 `FRAMEFILMBLUINK` |
| FrameFilm C3（实验性） | `firmware/frame_film_c3`（独立工程） | 3.98" 768×552 四色 | ESP32-C3、无 PSRAM / TF 卡，仅保存最后一幅单帧图；未实屏验收 |
| 信息屏基础工程 | `firmware/frame_film_info` | 7.5" 800×480 黑白 | FrameFilmCommon 通用主板，纯 SSR 薄客户端，无 LVGL |

> 基础版 / Pro / 电子相册 Max / Still 四机型共用同一套固件，靠机型宏 + `sdkconfig` 编译隔离；屏幕可在 `hal_epd.h` 中按机型自由选择（见下方「可选屏幕」）。其中 Max 直接使用佳显 ESP32-133C02 开发板，没有自研主板；Still 使用 FrameFilmCommon 自研主板（固定 7.09" 双面板）。

## 硬件开源工程

各产品的原理图、PCB、BOM、外壳与生产文件均在立创开源平台：

| 工程 | 说明 |
|------|------|
| [FrameFilm 标准版](https://oshwhub.com/kiritro/project_ttfkoxxv) | 冰箱贴基础版，E6 全彩 V2 |
| [FrameFilm 星火版](https://oshwhub.com/kiritro/project_uaqmgawa) | 电路优化版：NU1680 无线充电、32pin 3.7" E6 与 24pin 1.54" E6 兼容，提供三个硬件版本 |
| [FrameFilm Dock](https://oshwhub.com/kiritro/project_pgrmtgch) | 墨水屏底座（声卡 / HID / CDC） |
| [FrameFilm 通行证 NFC 版](https://oshwhub.com/kiritro/project_ydanphyj) | 通行证 Ark 衍生整机：ST25R3916 NFC、四按键、四块 N16R8 主板（NFC / QI，标准 / USB 加长） |
| [小萤 FilmReader](https://oshwhub.com/kiritro/project_bppplpbn) | 3.97" 黑白墨水屏阅读器衍生整机 |

**衍生模块：**

| 模块 | 说明 |
|------|------|
| [E-Ink 彩色 E6 墨水屏驱动模块](https://oshwhub.com/kiritro/project_wlvjnmls) | 适配 3.6 / 4 / 7.3 寸微雪、佳显 E6 彩色墨水屏 |
| [NU1680 无线充电接收模块](https://oshwhub.com/kiritro/project_tscyabux) | 5V / 1A，支持 Qi，15×10×0.8 mm，可选防倒灌，MIT 许可 |

> 主板设计与固件以本仓库为准；立创工程用于打样与复刻，BOM、装配与打样参数以各自工程附件为准。

## 核心功能

- **彩色电子纸显示**：断电保留画面，无背光、低功耗。
- **图像转换**：多种抖动算法，将照片转换为六色画面，支持单图、多帧与动画。
- **多种连接方式**：手机 / 网页走蓝牙；Pro、Ark / Ink 支持 WiFi；底座可用 USB。
- **安装方式**：冰箱贴为背部磁吸，电子相册 Max 桌面摆放。
- **设备端 UI 与内容 app**（通行证版 Ark / 墨水屏冰箱贴 Ink）：图片、模板、时钟、动图、通行证五个内容 app，含主菜单、系统设置、开机画面与休眠卡；n16r8 版另增卡包、拓麻歌子与喔Ink，两变体均可编 Game Boy 模拟器；支持 BLE 按键遥控（`0x4E`）、时间同步（`0x4D`）与实时日志（`0x5E/0x5F`）。Ink 为 8bpp 假彩色 UI 皮肤，与 Ark 同硬件同工程、编译期切换。
- **NFC 卡包**（仅通行证 NFC 版 / n16r8 变体）：ST25R3916 支持 NFC-A 读卡与卡模拟，可复制 M1 卡号、NTAG213/215/216 镜像，多卡切换并支持 BLE 远程建卡；深度休眠贴卡即可唤醒并直接进入卡包。
- **底座即电脑外设**（仅 Dock）：按键可作为 PC 键盘，USB 同时枚举出声卡与虚拟串口，可直接传图。
- **云端下发**：配合 Film-hub 可远程更新画面，或按时间自动轮播。

## 固件组件

三套主固件线均按 **`film_service` → `film_hal` → `film_sys`** 单向分层，不得逆依赖；`frame_film_info`、`frame_film_c3` 与 `blu_ink` 同构（`blu_ink` 与 C3 复用经典固件源码，只替换板级 / 存储实现）。

| 组件 | 说明 | `frame_film` | `frame_film_ark` | `frame_film_dock` |
|------|------|:---:|:---:|:---:|
| `film_sys` | 系统初始化、日志、配置、事件总线 | ✅ | ✅ | ✅ |
| `film_service` | BLE 通信、文件管理、照片播放、参数存储 | ✅ | ✅ | ✅ |
| `film_hal` | 电子纸、电池、LED、输入、SD、USB | ✅ | ✅ | ✅ |
| `film_app` | app 框架：调度、菜单、设置、内容 app | — | ✅ | — |
| `film_ui` | LVGL UI 层：页面生命周期、显示链路、资源 | — | ✅ | — |

> Dock 的 BLE 与 USB 共用同一套命令解析（`film_service/src/service_cmd.c`），新增命令只需改这一处。

## 可选屏幕

屏幕不与机型绑定：在 `hal_epd.h` 的对应机型分支内，把目标 `EPD_SELECT_E6_*` 置 `1`、其余置 `0` 即可切换。

| 屏幕 | 分辨率 | 面板 ID | 宏 | 驱动 |
|------|--------|---------|-----|------|
| 3.68" | 792×528 | 0x01 | `EPD_SELECT_E6_3_68_792_528` | `hal_epd_368.c` |
| 3.70" | 720×480 | 0x02 | `EPD_SELECT_E6_3_70_720_480` | `hal_epd_370.c` |
| 3.6" | 600×400 | 0x03 | `EPD_SELECT_E6_3_60_600_400` | `hal_epd_360.c` |
| 1.54" | 240×240 | 0x04 | `EPD_SELECT_E6_1_54_240_240` | — |
| 7.09" 双面板 | 1200×1600 | 0x05 | `EPD_SELECT_E6_7_09_1600_1200` | `hal_epd_709.c` |
| 3.64" | 760×568 | 0x06 | `EPD_SELECT_E6_3_64_760_568` | `hal_epd_364.c`（Dock 默认） |
| 3.98" | 768×552 | 0x07 | `EPD_SELECT_E6_3_98_768_552` | `hal_epd_398.c` |
| 3.98" 四色 | 768×552 | 0x08 | `EPD_SELECT_E4_3_98_768_552` | `hal_epd_398e4.c` |
| 3.97" 黑白 | 800×480 | — | — | FilmReader 采用 SSD1677（四灰阶），本仓库无驱动 |

> `0x07`（SE0398 3.98"）为新增可选屏，默认关闭，需手动置 `1` 启用；它走 4 线 SPI + DC，仅适用于 STD / Pro 的接线（Max 无 DC 脚）。
> `0x08`（JD79665AA 3.98" 四色）只有黑/白/黄/红，ForFilm 检测到该面板后自动按四色出图；全刷约 15 s，同样只适用于 STD / Pro 接线。
> 3.97" 黑白屏（SSD1677）用于衍生整机「小萤 FilmReader」，运行 CrossMux 固件，本仓库各固件工程均未包含其驱动，详见下方「小萤 FilmReader」。
> 面板 ID 随 `0x42` 回包给连接端，客户端据此校正分辨率；客户端机型仍以 BLE 广播名为准（`0x02` 同时用于 Pro、Ark、Ink 与 blu-ink，必须靠广播名区分）。
> `firmware/frame_film_c3` 固定使用 `0x08`（JD79665AA 四色）；`firmware/blu_ink` 固定使用 `0x02`（3.70" 720×480），二者均无屏幕选择宏。

## 硬件规格

### FrameFilm（基础版）

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3 WROOM N16R8 |
| 显示屏 | 彩色电子纸 3.6" 600×400 (WFT驱动) |
| 存储 | TF卡 最大32GB 或 内置SDnand |
| 通信 | 蓝牙 BLE 4.2 |
| 交互 | 旋转编码器（带按键） |
| 电池 | 锂电池 304040规格 1.5mm插头 |
| 尺寸 | 约 92 × 60 × 7 mm |
| 安装方式 | 背部磁吸 磁铁 2x12mm-1mm 1x15mm-2mm |

### FrameFilm Pro

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3 mini N4R2 |
| 显示屏 | 彩色电子纸 3.68" 792×528 (SE0368-C驱动) |
| 存储 | 内置SDnand |
| 通信 | 蓝牙 BLE 4.2 / WiFi |
| 交互 | 三按键 |
| 电池 | 锂电池 244147规格 |
| 充电 | 支持无线充电（兼容 MagSafe 充电器） |
| 尺寸 | 约 90 × 59 × 5 mm |
| 安装方式 | 背部磁吸 magasafe磁环 |

### FrameFilm Ink（墨水屏冰箱贴）

与通行证版 Ark 同硬件、同固件工程（`firmware/frame_film_ark`），编译期切换为 Ink 墨水屏冰箱贴 UI 皮肤（`CONFIG_FILM_UI_INK`）；界面采用 8bpp ColorFast 假彩色：彩底走 55 色色板，黄卡为 mono 差分活区，蓝牙名 `FRAMEFILMINK-`。

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3 N4R2（4MB Flash / Quad PSRAM）或 N16R8（16MB Flash / Octal PSRAM） |
| 显示屏 | 彩色电子纸 3.70" 720×480（面板 ID `0x02`） |
| 存储 | TF卡（带检测脚） |
| 通信 | 蓝牙 BLE 4.2（广播名 `FRAMEFILMINK-`） |
| 交互 | 三按键（上 / 下 / 确认，低有效）；n16r8 NFC 版为四按键（多一个 GPIO18 返回键） |
| 灯效 | WS2812（白=未连接、绿=已连接、红=低电） |
| 电池 | 锂电池，带电量检测 |

### FrameFilm Max（电子相册）

| 参数 | 规格 |
|------|------|
| 主控芯片 | 佳显 ESP32-133C02 开发板（ESP32-S3 N16R8，16MB Flash / Octal PSRAM） |
| 显示屏 | 彩色电子纸 7.09" 1200×1600 双面板 |
| 存储 | TF卡 |
| 通信 | 蓝牙 BLE 4.2 |
| 交互 | 三按键 |
| 灯效 | 无 RGB LED |
| 电池 | 无电池电量检测 |

> Max 没有自研主板，整机基于佳显 ESP32-133C02 开发板搭建；自研主板机型另命名为 **FrameFilm Still**，固件为 `firmware/frame_film` 的 `FRAMEFILM_STILL` 机型。

### FrameFilm Still

基于 FrameFilmCommon 自研主板（ESP32-S3-WROOM-1-N16R8），屏幕固定 7.09" 1200×1600 双面板（面板 ID `0x05`），引脚以网表 `Netlist_Common_2026-12-29` 为准（与 `hardware/model/FrameFilmCommon/pinmap.csv` 一致）。

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3-WROOM-1-N16R8（16MB Flash / 8MB Octal PSRAM） |
| 显示屏 | 彩色电子纸 7.09" 1200×1600 双面板（4 线 SPI：SCL48 / MOSI47 / MISO10 / RST12 / BUSY11，双片选 CSB_M=GPIO14、CSB_S=GPIO21；DC/X 13 未使用） |
| 存储 | TF卡（4-bit SDMMC，无检测脚） |
| 通信 | 蓝牙 BLE 4.2 |
| 交互 | 单按键 KEY（GPIO4，低有效，单击/长按；兼作唤醒脚） |
| 灯效 | 单颗 WS2812（GPIO5） |
| 电池 | 锂电池，带电量检测（ADC GPIO6 / 采样使能 GPIO7） |
| 外设供电 | 3V3CTRL（GPIO9，高=给 EPD/TF/音频上电） |
| 下载 | USB-C + CH343P 串口（GPIO43/44），另有原生 USB（GPIO19/20，固件暂未用） |
| 音频接口 | U6 10Pin FPC（AUDIO1~7），固件暂未用 |

### FrameFilm 通行证（Ark）

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3 N4R2（4MB Flash / Quad PSRAM） |
| 显示屏 | 彩色电子纸 3.70" 720×480（面板 ID `0x02`） |
| 存储 | TF卡（带检测脚） |
| 通信 | 蓝牙 BLE 4.2 |
| 交互 | 三按键（上 / 下 / 确认，低有效）；n16r8 NFC 版为四按键（多一个 GPIO18 返回键） |
| 灯效 | WS2812（白=未连接、绿=已连接、红=低电） |
| 电池 | 锂电池，带电量检测 |

> n16r8 变体集成 ST25R3916 NFC（**NFC 仅在 n16r8 编译**），按键为四键；详见下方「通行证 NFC 版（衍生整机）」。

### FrameFilm Dock（墨水屏底座）

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3 N16R8（16MB Flash / Octal PSRAM） |
| 显示屏 | 彩色电子纸 3.64" 760×568（面板 ID `0x06`） |
| USB | 复合设备：UAC 声卡 + HID 键盘 + CDC 虚拟串口（VID/PID `0x303A`/`0x8000`） |
| 音频 | ES8311 + NS4150B 语音模块（麦克风 + 扬声器） |
| 交互 | 三按键（作为 PC 键盘键值发送） |
| 通信 | 蓝牙 BLE 4.2 + USB |

### FrameFilm Blu-Ink

独立板级固件（`firmware/blu_ink`）：复用经典 `frame_film` 的服务层 / 系统层与 3.70" 屏驱动，只替换板级 HAL，不修改经典固件源码。

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3FH4R2（4MB Flash + 2MB Quad PSRAM） |
| 显示屏 | 彩色电子纸 3.70" 720×480（面板 ID `0x02`） |
| 存储 | 外挂 W25Q64（8MB SPI NOR，FAT + 磨损均衡，挂载到 `/sdcard` 替代 TF 卡） |
| 通信 | 蓝牙 BLE 4.2（广播名 `FRAMEFILMBLUINK-`） |
| 交互 | 单按键 GPIO0（单击=下一张；同时为低电平唤醒脚，按住上电会进下载模式） |
| 灯效 | 无 WS2812（LED 接口空实现） |
| 电池 | ADC GPIO4，100k / 200k 分压（×1.5），带电量检测 |

### FrameFilm C3（实验性）

独立 ESP32-C3 工程（`firmware/frame_film_c3`），复用经典固件的 BLE / OTA / 参数 / 显示调度与 JD79665AA 行式驱动；当前为开发板配置，未经实屏验收。

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-C3（4MB Flash，无 PSRAM） |
| 显示屏 | 3.98" 768×552 四色（JD79665AA，只支持黑 / 白 / 黄 / 红，面板 ID `0x08`） |
| 存储 | 无 TF 卡：Flash 双 bank 只保存最后一幅单帧 v1 `.film`（212000 字节） |
| 通信 | 蓝牙 BLE 4.2（广播名 `FRAMEFILMC3`）；WiFi 默认关闭（上游下载路径依赖 PSRAM） |
| 交互 | 裸开发板默认无按键 / LED / 电池检测（电量回报 255 = 未知） |
| 屏幕引脚 | 默认 MOSI 3 / SCK 4 / CS 5 / DC 6 / RST 7 / BUSY 10（低有效），menuconfig 可改 |
| 构建 | `idf.py build`（Windows ESP-IDF 5.3.1 验证过；未进 CI） |

### FrameFilmInfo（信息屏基础工程）

面向 FrameFilmCommon 通用主板（ESP32-S3-WROOM-1-N16R8）的纯 SSR 薄客户端，不引入 LVGL，不做设备端排版合成，使用专用 FFSP 屏幕包；SD 卡仅作可选缓存。

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3-WROOM-1-N16R8（16MB Flash / 8MB Octal PSRAM） |
| 显示屏 | GDEM075T41WT 7.5" 800×480 黑白 1bpp（面板 ID `0x09`，U8 单面板 4 线 SPI） |
| 通信 | 蓝牙 BLE 4.2（广播名 `FRAMEFILMINFO`） |
| 交互 | 单按键 GPIO4（单击下一页 / 双击上一页 / 长按强制同步，EXT0 唤醒） |
| SD 卡 | 4-bit SDMMC，无检测脚；仅缓存，挂载失败降级为无缓存且不自动格式化 |

## 小萤 FilmReader（衍生整机）

小萤 FilmReader 是基于 FrameFilm 主板制作的 **3.97 寸黑白墨水屏阅读器**，属于 FrameFilm 的衍生整机：核心电路沿用 FrameFilm 主板，主要在 PCB 拼接（panel）、外壳、前面板与整机装配上适配。它没有触摸与背光，只有四个按键，价值在于可低成本复刻、改固件与换外壳。

**立创开源工程（原理图 / PCB / BOM / 外壳 / 前面板）：** <https://oshwhub.com/kiritro/project_bppplpbn>

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3（16MB Flash / 8MB PSRAM） |
| 显示屏 | 黑白四灰阶 3.97" 800×480（SSD1677） |
| 存储 | SD 卡（4-bit SDMMC） |
| 交互 | 四按键：UP / DOWN / CONFIRM+PWR / BACK |
| 充电 | MagSafe 无线充电 |
| 其他 | 32.768 kHz RTC 晶振、WS2812 状态灯、深度休眠外设断电 |
| 主板配置 | 沿用 FrameFilm 主板；焊点 P1 断开 / P2 断开 / P3 连接 |

- **固件**：使用 [CrossMux](https://github.com/0x1abin/crossmux)，本机适配版见 [kirmisaki/crossmux](https://github.com/kirmisaki/crossmux)
- **刷写**：用 [ForFilm Web 工具](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/) 的「串口烧录」写入立创工程附件中的 `firmware.factory.bin`
- **复刻资料**：外壳 `FilmReader外壳.3mf`、`BOM_Board_FilmReader材料清单.xlsx` 均在立创工程附件中；前面板按亚克力 0.8 mm、要背胶、普通遮光、背面印刷打样
- **复刻交流群**：1103626779

> 主板设计与 FrameFilm 共用，遵循本仓库 GPLv3 许可；阅读器固件与整机资料分别在 CrossMux 仓库与立创工程维护。

## 通行证 NFC 版（衍生整机）

通行证 NFC 版是基于 FrameFilm 通行证版 Ark 的衍生整机：核心电路、固件与 UI 框架沿用本仓库，主要在外壳、前面板、NFC 模块与整机装配上适配。相比基础 Ark，它增加 ST25R3916 全功能 NFC 与返回键，并把主板统一为 N16R8。

**立创开源工程（原理图 / PCB / BOM / 外壳 / 前面板）：** <https://oshwhub.com/kiritro/project_ydanphyj>

| 参数 | 规格 |
|------|------|
| 主控芯片 | ESP32-S3 N16R8（16MB Flash / 8MB Octal PSRAM） |
| 显示屏 | 彩色电子纸 3.70" 720×480（E6 六色） |
| NFC | ST25R3916（**不要用 ST25R3916B**），独立 3.3V 常供电 |
| 存储 | TF 卡 / SD NAND 二选一 |
| 交互 | 四按键：上 6 / 下 4 / 确认 5 / 返回 18（低有效） |
| 灯效 | WS2812（白=未连接、绿=已连接、红=低电） |
| 电池 | 锂电池，带电量检测 |
| 无线充电 | NFC 版无板载 Qi，可外挂 NU1680；QI 版主板板载 |
| 通信 | 蓝牙 BLE 4.2 |

- **NFC 能力**：NFC-A 读卡与卡模拟；M1 仅复制/模拟 UID、ATQA、SAK（不含扇区数据），NTAG213/215/216 支持整片镜像；卡包默认即卡模拟，双击确认键进入读卡页，休眠时贴卡唤醒后跳过开机画面直接进卡包。
- **BLE 建卡**：上位机可远程写入卡名称、类型、UID、ATQA/SAK、NTAG 镜像与 1-bit 封面，并支持列表、选中、重命名、删除。
- **主板**：四块均为 N16R8，按 NFC 与板载 Qi 分为 NFC 标准 / NFC USB 加长 / QI 标准 / QI USB 加长；USB 加长版用于通行证外壳，QI 版也用于小萤 FilmReader。
- **固件**：使用 `firmware/frame_film_ark/`，**NFC 仅在 n16r8 变体编译，NFC 版必须选 n16r8**：

    ```bash
    cd firmware/frame_film_ark
    .\build.ps1 ark n16r8 flash COM15
    ```

- **烧录 / 升级**：用 [ForFilm Web 工具](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/) 串口烧录或 BLE OTA；n16r8 与 n4r2 不能互刷。
- **能力边界**：不支持 NFC-B / NFC-F 与 M1 扇区读取/模拟，M1 仅模拟卡号，不能替代需要扇区校验的门禁卡；请仅用于自己有权使用的卡片与场景。

> 复刻资料与焊点配置（屏幕 P1~P3、NFC 供电 P4/P5、SPI / I²C 选择）以立创工程文档为准。

## 项目结构

```
FrameFilm/
├── assets/                     # 资源文件
│   └── pic/                   # 产品图片和渲染图
│
├── docs/                      # 文档资料
│   ├── blecmd/                # BLE 通信协议文档
│   ├── datasheet/             # 芯片和模块数据手册
│   ├── film/                  # film 文件格式规范
│   ├── filmhub/               # 云端相框服务设计文档
│   ├── filmagent/             # 语音交互（FilmAgent）设计与音频驱动
│   ├── hardware/              # 硬件规格说明文档
│   ├── knowledge/             # AI 知识库（架构/规范/命令速查）
│   ├── wifi/                  # WiFi 功能说明
│   ├── ci-builds.md           # 自动构建与发布说明（Ark/Ink、经典 Pro、blu-ink、ForFilm Pages）
│   └── ARK_CHANGELOG.md       # 通行证版更新日志
│
├── firmware/                   # 设备固件 (ESP-IDF)
│   ├── frame_film/            # 冰箱贴 / 电子相册本体（四机型，可切换屏幕）
│   │   ├── components/
│   │   │   ├── film_service/  # 服务层
│   │   │   ├── film_sys/      # 系统层
│   │   │   └── film_hal/      # 硬件抽象层
│   │   ├── main/              # 主程序
│   │   └── sdkconfig_*        # 各机型配置 (std/pro/max/still)
│   ├── frame_film_ark/        # 通行证版 Ark / 墨水屏冰箱贴 Ink（单机型；含 app 框架与 UI 层）
│   ├── frame_film_dock/       # 墨水屏底座（单机型；BLE + USB）
│   ├── frame_film_info/       # 信息屏基础工程（单机型；纯 SSR 薄客户端）
│   ├── frame_film_c3/         # FrameFilm C3（ESP32-C3 + JD79665AA，实验性）
│   └── blu_ink/               # Blu-Ink（独立板级固件，复用经典固件服务层）
│
├── app/                        # 手机 App
│   ├── android/                # Ark Android 客户端（Kotlin 通信内核）
│   └── flutter_app/            # Ark Flutter 客户端（当前主线 UI）
│
├── hardware/                   # 硬件设计
│   ├── pcb/                   # PCB 电路原理图
│   └── model/                 # 外壳 3D 模型（含 FrameFilmCommon 主板说明与引脚表）
│
├── server/                     # 云端服务
│   └── filmhub/               # film-hub（局域网后端 + 管理前端）
│       ├── backend/           # 后端 API 服务 (FastAPI)
│       └── web/               # Web 管理前端
│
├── tools/                      # 开发工具
│   ├── ForFilm/               # Web 端相框管理工具（BLE / USB / 串口）
│   ├── ForFilmOld/            # 旧版 ForFilm 归档
│   ├── wechart/               # 微信小程序
│   ├── framefilm-dock-upload/ # 底座 USB 传图工具
│   ├── convert/               # 照片转换工具
│   ├── ci/                    # CI 固件清单 / 镜像脚本
│   ├── ui-mockup/             # 设备端 UI 视觉设计稿
│   ├── ui-assets/             # UI 图标 / 开机图资源生成（含 Ink 专属图标）
│   ├── ui-fonts/              # UI 字库生成
│   ├── clock-font/            # 时钟大字号字库生成
│   ├── ark-font/              # Ark / Ink 字库生成
│   ├── ark-pass-editor/       # 通行证档案编辑工具
│   ├── ark-ui-simulator/      # Ark UI 模拟器
│   ├── epd-panel-lab/         # 屏幕面板实验工具
│   ├── epd-profile/           # 屏幕参数标定 / 配置
│   ├── gb-test-roms/          # GB 测试 ROM 与参考画面
│   ├── info-ui-mockup/        # 信息屏 UI 原型
│   ├── nfc_epd_probe/         # NFC 刷无源墨水屏探测
│   ├── pn7160-test/           # PN7160 NFC 测试
│   ├── wifi-transfer-tests/   # WiFi 直传测试
│   └── film_viewer/           # film 文件查看器
│
├── .github/workflows/          # CI：ark-builds / frame-film-builds / bluink-builds / forfilm-pages
│
├── AGENTS.md                   # AI 开发指南
├── README.md                   # 项目说明文档（中文）
├── README.en.md                # 英文说明文档
└── LICENSE                     # 许可证
```

## 快速开始

### 固件开发

固件共六个工程，**只有 `frame_film` 需要先做机型配置**（替换 sdkconfig + 修改机型宏 + 选屏）；`frame_film_ark`（通行证版 Ark / 墨水屏冰箱贴 Ink，单机型，支持 4MB/Quad 与 16MB/Octal 两种存储变体）默认直接编译，切换方式见下文；`frame_film_dock`（底座，单机型）、`frame_film_info`（信息屏，单机型）、`blu_ink`（独立板型）与 `frame_film_c3`（ESP32-C3 实验工程）直接编译烧录。

> app 框架与 UI 层（LVGL UI 层 + app 层）**仅 `frame_film_ark` 有**（Ark 与 Ink 两套 UI 皮肤共用）；`frame_film` 是经典固件（无 app 层 / UI 层）。

以下为 **`frame_film`（四机型）** 的配置步骤：

1. **环境要求**
   - ESP-IDF v5.5.4（与仓库 CI 保持一致）

2. **配置目标机型与屏幕**
   - 替换 `sdkconfig`：将 `firmware/frame_film/sdkconfig_<机型>` 复制为 `sdkconfig`
   - 修改设备类型宏：编辑 `firmware/frame_film/components/film_sys/inc/sys_cfg.h`，将对应机型宏置 1（三选一）
   - 选择屏幕：编辑 `firmware/frame_film/components/film_hal/inc/hal_epd.h`，在对应机型分支内将目标屏幕的 `EPD_SELECT_E6_*` 置 1、其余置 0

   | 机型 | 替换用的 sdkconfig | sys_cfg.h 宏 | 默认屏幕 |
   |------|--------------------|--------------|---------|
   | 基础版 | `sdkconfig_std` | `FRAMEFILM_STD` | 3.6" 600×400 |
   | Pro 版 | `sdkconfig_pro` | `FRAMEFILM_PRO` | 3.68" 792×528 |
   | Max 版（电子相册，佳显 ESP32-133C02 开发板） | `sdkconfig_max` | `FRAMEFILM_MAX` | 7.09" 1200×1600 双面板 |
   | Still 版（FrameFilmCommon 自研主板） | `sdkconfig_still` | `FRAMEFILM_STILL` | 7.09" 1200×1600 双面板 |

   可选屏幕与对应宏见上方「可选屏幕」表。

   也可以不改头文件，直接用构建脚本 / 预设指定机型与硬件规格（推荐）：

   ```bash
   cd firmware/frame_film
   .\build.ps1                          # Pro n4r2（默认）
   .\build.ps1 pro n16r8 flash COM15    # Pro n16r8
   .\build.ps1 std                      # 基础版（仅 n16r8）
   .\build.ps1 max                      # 电子相册 Max（仅 n16r8）
   .\build.ps1 still                    # Still（仅 n16r8）
   ```

   手工方式示例（与 `build.ps1` 等价）：

   ```bash
   cd firmware/frame_film
   cp sdkconfig_std sdkconfig   # 示例：基础版；Pro/Max/Still 版同理
   ```

3. **编译固件**
   ```bash
   idf.py build
   ```

4. **烧录固件**
   ```bash
   idf.py flash monitor
   ```

#### 用 ForFilm 网页烧录固件（无需 ESP-IDF 环境）

ForFilm 的「设置 → 串口烧录 · 完整固件」通过浏览器的 Web Serial 直接写 Flash，等价于 `idf.py flash`。相比蓝牙 OTA 更快，且能刷 bootloader 与分区表（OTA 只能写应用分区）。

1. 打开 [ForFilm Web 工具](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/)。本地使用方式见 [tools/ForFilm/README.md](tools/ForFilm/README.md)（需以 `tools` 为根启动静态服务）。
2. 使用桌面版 Chrome / Edge（支持 Web Serial；Safari、Firefox 不支持），USB 线连接设备。
3. 进入「设置 → 串口烧录」，点「检测串口」选择设备对应的 COM 口。
4. 点「选择固件文件」：
   - 分文件烧录：一次全选 `build/` 下的 `bootloader.bin`、`partition-table.bin`、`ota_data_initial.bin`、`frame_film.bin`，偏移按文件名自动匹配（0x0 / 0x8000 / 0x29000 / 0x30000）。
   - 整片烧录：只选一个由 `idf.py merge-bin` 生成的合并镜像，页面会按文件内容识别并从 0x0 写入。
5. 波特率保持默认 460800（可选「先整片擦除」），点「开始烧录」。
6. 烧录完成后设备自动复位，需要重新连接蓝牙。

> 烧录前先关闭 `idf.py monitor` 等占用串口的程序。只选应用镜像时不要勾选「合并镜像」，否则会从 0x0 写入并覆盖 bootloader。
> `frame_film_ark`、`frame_film_dock`、`frame_film_info`、`blu_ink` 与 `frame_film_c3` 的 `build/` 产物同样可以用这个入口烧录。

**通行证版 / 底座：**

```bash
cd firmware/frame_film_ark   # Ark 通行证版 / Ink 墨水屏冰箱贴（3.70" 720×480；n16r8 为四按键 + NFC）
.\build.ps1 ink n4r2                     # Ink 墨水屏冰箱贴 UI + n4r2：4MB Flash / Quad PSRAM（默认）
.\build.ps1 ink n16r8 flash COM15        # Ink 墨水屏冰箱贴 UI + n16r8：16MB Flash / Octal PSRAM（NFC）
.\build.ps1 ark n4r2                     # Ark 经典 UI + n4r2
.\build.ps1 ark n16r8 flash COM15        # Ark 经典 UI + n16r8

cd firmware/frame_film_dock  # 墨水屏底座 FRAMEFILMDOCK（3.64" 760×568）
idf.py build flash monitor

cd firmware/frame_film_info  # 信息屏基础工程 FRAMEFILMINFO（7.5" 800×480 黑白）
.\build.ps1

cd firmware/blu_ink          # Blu-Ink FRAMEFILMBLUINK（3.70" 720×480）
idf.py build flash monitor

cd firmware/frame_film_c3    # FrameFilm C3（ESP32-C3，3.98" 四色，实验性）
idf.py build
```

> `frame_film_ark` 有四套配置 `sdkconfig_{ink,ark}_{n4r2,n16r8}`，用 `build.ps1 <ink|ark> <n4r2|n16r8>` 或 VS Code 的 `ESP-IDF: 选择项目配置`（预设 `ink-n4r2` / `ink-n16r8` / `ark-n4r2` / `ark-n16r8`）切换；`ink` 为墨水屏冰箱贴 UI，`ark` 为经典通行证 UI。`frame_film_dock` 只有一份 `sdkconfig`。都不需要改机型 / 屏幕宏。**NFC 功能只在 n16r8 变体编译。**

#### 使用 VS Code ESP-IDF 插件

项目已包含 `.vscode/settings.json`（IDF 路径已配置），按以下步骤即可编译烧录：

1. 安装扩展：VS Code 扩展商店搜索 **Espressif IDF** 并安装
2. 打开项目：文件 → 打开文件夹 → 选择 `firmware/frame_film`（通行证版选 `firmware/frame_film_ark`，底座选 `firmware/frame_film_dock`）
3. 配置机型：与命令行方式相同（替换 `sdkconfig` + 修改 `sys_cfg.h` 机型宏）—— **仅 `frame_film` 需要；`frame_film_ark` / `frame_film_dock` 跳过此步**
4. 选择目标芯片：底部状态栏点击芯片图标，选择 **esp32s3**
5. 通行证版选配置：命令面板 → **`ESP-IDF: 选择项目配置`** → `ink-n4r2`（默认）/ `ink-n16r8` / `ark-n4r2` / `ark-n16r8`；构建目录为 `build_<ui>_<variant>`
6. 选择串口：底部状态栏点击 **COM 端口**，选择设备对应的串口
7. 编译：点击底部状态栏的 **构建图标（火焰）**，或按 `Ctrl+E` 然后 `B`
8. 烧录：点击 **烧录图标**，或按 `Ctrl+E` 然后 `F`
9. 串口监视：点击 **监视图标**，或按 `Ctrl+E` 然后 `M`（`Ctrl+]` 退出）

> 提示：首次构建时间较长属正常；若更换串口/芯片，在底部状态栏重新选择即可。

### 手机 App（通行证版）

Ark 的手机端当前主线是 **Flutter** 工程（`app/flutter_app/`），复用 `app/android/` 里的 Kotlin BLE / WiFi Direct 通信内核，不使用 WebView：

- 六页：连接、Frame、Film、动画、通行证、设置
- 两套视觉：ForFilm 暖色圆角、明日方舟 PRTS 炭灰黑白冷蓝
- 连接后 BLE 负责控制与状态，图片 / 动画 / 通行证 / OTA 走临时 WiFi Direct 直传

构建、验证范围与签名配置见 [app/flutter_app/README.md](app/flutter_app/README.md) 与 [docs/ci-builds.md](docs/ci-builds.md)。

### 底座 USB 传图

底座插到电脑后会枚举出虚拟串口，可直接用现成脚本传图：

```bash
# 上传一张图片（自动找串口 → 握手 → 转换 → 上传 → 回读校验）
python tools/framefilm-dock-upload/scripts/dock_upload.py photo.jpg

# 列出 / 校验设备上已有的 film 文件
python tools/framefilm-dock-upload/scripts/dock_upload.py --list
```

完整参数与排查表见 [tools/framefilm-dock-upload/SKILL.md](tools/framefilm-dock-upload/SKILL.md)。

### 照片转换

#### ForFilm
ForFilm Web 工具，支持以下功能：

- **照片格式转换** - 将普通照片转换为 .Film 格式文件
- **蓝牙连接** - 与 FrameFilm 设备通过蓝牙连接实现控制和文件传输管理
- **USB 连接** - 连接底座（Dock）的虚拟串口进行配置与传图
- **串口烧录** - 通过浏览器直接烧录固件（esptool）
- **OTA升级** - 无线更新设备固件
- **抖动效果调整** - 实时调整照片转换参数和抖动效果
- **高级色彩** - Ark / Ink 支持 46 / 55 色索引色输出，Pro / Ark / Ink 支持 SZ 增强；可连接经典三机型、Ark / Ink、Blu-Ink、FrameFilm C3 与 Dock

**在线工具（GitHub Pages）：**
👉 [FrameFilm Web 工具](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/)

#### 微信小程序

FrameFilm 微信小程序，方便在手机端管理和传输照片：

- **蓝牙连接** - 连接 FrameFilm 设备进行通信
- **相框管理** - 管理多个相框设备
- **照片传输** - 从手机相册上传或直接拍照发送到设备
- **手绘创作** - 在手机上手绘图案并发送显示

**小程序码，扫码即可体验。**  
![小程序码](assets/pic/wechartQR.png)

#### Film-hub（云端相框服务）

局域网部署的云端相框服务，为设备提供 WiFi 内容推送、模板渲染与远程管理能力：

- **设备管理** - 设备心跳注册与认领，实时查看电量、在线状态与设备配置
- **相册管理** - 批量上传照片，服务端转换生成 film 文件
- **模板引擎** - 内置日历/天气/备忘录/倒计时等模板，支持画布拖拽自定义
- **轮播流** - 编排多模板轮播（相对/绝对时间调度），设备定时拉取更新
- **AI 接入** - 对话生成模板、AI 生图

**技术栈：** FastAPI + SQLite + Vue 3，单机局域网部署。

- 设计文档：[docs/filmhub/](docs/filmhub/)（需求与技术方案）
- 后端源码：`server/filmhub/backend/` ｜ Web 前端：`server/filmhub/web/`

#### FilmAgent（研究/设计中）

面向底座的语音交互方向：语音对话驱动墨水屏生成画面，并复用 Film-hub 后端。当前处于设计与音频驱动阶段，见 [docs/filmagent/](docs/filmagent/)。

## 开发指南

详细的开发文档请参考各模块 README：

- [固件开发](firmware/README.md) - ESP32 固件代码开发
- [AI 开发指南](AGENTS.md) - 分层约束、机型/屏幕矩阵、BLE 命令速查、常见陷阱
- [Flutter 手机 App](app/flutter_app/README.md) - 页面、双主题与 WiFi Direct 直传
- [Ark Android 通信内核](app/android/README.md) - Kotlin BLE / P2P 实现
- [硬件设计](hardware/README.md) - PCB 和外壳设计文件
- [工具使用](tools/README.md) - ForFilm Web 工具和辅助脚本
- [微信小程序](tools/wechart/README.md) - 小程序源码
- [自动构建与发布](docs/ci-builds.md) - CI 产物、清单与签名说明
- [Film-hub 云端服务](docs/filmhub/) - 相框云服务需求与技术方案

技术文档目录：

- [docs/blecmd/](docs/blecmd/) - BLE 通信协议文档
- [docs/datasheet/](docs/datasheet/) - 芯片和模块数据手册
- [docs/film/](docs/film/) - Film 文件格式规范
- [docs/filmhub/](docs/filmhub/) - 云端相框服务需求与技术方案
- [docs/filmagent/](docs/filmagent/) - 语音交互设计与音频驱动
- [docs/hardware/](docs/hardware/) - 硬件规格说明
- [docs/knowledge/](docs/knowledge/) - AI 知识库（架构/规范/命令速查）
- [docs/wifi/](docs/wifi/) - WiFi 功能说明

## 免责声明

本项目（FrameFilm/帧影）为开源学习与兴趣制作项目，所提供的一切源码、硬件设计、文档及资料均按「现状」提供，仅供学习、研究与非商业用途参考。

- 本项目不提供任何明示或暗示的保证，包括但不限于对适销性、特定用途适用性及不侵权的保证。
- 使用者应自行评估并承担因使用本项目资料（包括固件烧录、电路制作、电池连接、磁吸安装、无线充电等）所产生的一切风险与后果；因操作不当、硬件差异或元件批次差异导致的设备损坏、数据丢失、人身伤害或财产损失，项目作者与贡献者不承担任何责任。
- 本项目涉及蓝牙、WiFi、云端服务等功能，使用者须遵守所在国家/地区的法律法规及无线电管理规定，不得用于任何违法用途。
- 使用者基于本项目代码或资料所实施的任何行为（包括但不限于复制、修改、分发、商业使用或二次开发）若引发侵犯第三方权利（如知识产权、商标、专利、肖像、隐私等）或其他纠纷，均由实施该行为的使用者自行承担全部责任，本项目作者与贡献者概不负责。
- 项目中的产品图片、渲染图及品牌名称仅供参考，不构成任何商业承诺或质量保证。

使用本项目即视为已阅读并同意上述条款。

## 开源许可

本项目基于 [GNU General Public License v3.0 (GPLv3)](LICENSE) 开源。

## 致谢

- [ESP-IDF](https://github.com/espressif/esp-idf) - ESP32 开发框架
- [LVGL](https://lvgl.io/) - 设备端 UI 图形库
- [Flutter](https://flutter.dev/) - 移动端 App 框架
