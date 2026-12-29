# FrameFilm（帧影）

[中文](README.md) ｜ [English](README.en.md)

<div align="center">

![FrameFilm family](assets/pic/framefilm.jpg)

*Color e-paper display × low power × multi-platform transfer*

[![License](https://img.shields.io/badge/license-GPL--3.0-blue.svg)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-ESP32-green.svg)](https://www.espressif.com/) 

</div>

---

## Project Overview

FrameFilm（帧影）is a family of color e-paper products and the tools that go with them.

The hardware includes fridge magnets (Standard / Pro), the Ink e-paper fridge magnet, the Max desktop photo album (built on the Good Display ESP32-133C02 dev board), the large Still photo frame, the Ark passport edition and the Dock e-paper base, plus derivative builds such as the Xiaoying FilmReader and the Passport NFC edition; there are also two independent board firmware targets (Blu-Ink and the experimental FrameFilm C3) and the FrameFilmInfo project for the FrameFilmCommon mainboard. Every product uses an e-paper panel that keeps its image without power, and accepts images from a phone, the web or a cloud service over Bluetooth, WiFi or USB.

"帧影" means "one frame, one shadow — freezing time". The English name FrameFilm combines "frame" and "film".

Companion software includes the on-device apps (photos / templates / clock / animation / passport; the NFC edition adds wallet, tamago and woink; both variants can also build a Game Boy emulator), the ForFilm web tool, a WeChat mini program, a Flutter mobile app, and the self-hosted Film-hub cloud service.

## Product Line

| Product | Firmware directory | Display | Highlights |
|------|---------|------|------|
| Fridge magnet Standard | `firmware/frame_film`（`FRAMEFILM_STD`） | 3.6" 600×400 | Rotary encoder with button, WS2812 LED |
| Fridge magnet Pro | `firmware/frame_film`（`FRAMEFILM_PRO`） | 3.68" 792×528 | Three buttons, WiFi, wireless charging |
| E-paper fridge magnet Ink | `firmware/frame_film_ark`（`ink` config） | 3.70" 720×480 | 8bpp pseudo-color UI (color base + yellow card mono diff), BLE name `FRAMEFILMINK` |
| Photo album Max | `firmware/frame_film`（`FRAMEFILM_MAX`） | 7.09" 1200×1600 dual panel | On the Good Display ESP32-133C02 dev board; three buttons, no LED |
| Still | `firmware/frame_film`（`FRAMEFILM_STILL`） | 7.09" 1200×1600 dual panel | Custom FrameFilmCommon mainboard; single key, one WS2812, battery sensing |
| Passport edition Ark | `firmware/frame_film_ark` | 3.70" 720×480 | Single model; app framework and LVGL UI layer |
| Passport NFC edition | `firmware/frame_film_ark` (n16r8) | 3.70" 720×480 | Derivative build: ST25R3916 NFC, four buttons, wallet app, tag-tap wake |
| E-paper Dock | `firmware/frame_film_dock` | 3.64" 760×568 | USB composite device: audio + HID keyboard + CDC serial |
| Xiaoying FilmReader | Derivative build (FrameFilm mainboard + CrossMux firmware) | 3.97" 800×480 four-gray | Monochrome e-paper reader; four buttons, SD card, wireless charging |
| Blu-Ink | `firmware/blu_ink` (standalone, reuses classic service layer) | 3.70" 720×480 | ESP32-S3FH4R2 board, single button, external W25Q64 storage, no LED; BLE name `FRAMEFILMBLUINK` |
| FrameFilm C3 (experimental) | `firmware/frame_film_c3` (standalone) | 3.98" 768×552 four-color | ESP32-C3, no PSRAM / TF card, keeps only the last single frame; not verified on panel |
| FrameFilmInfo | `firmware/frame_film_info` | 7.5" 800×480 monochrome | FrameFilmCommon mainboard, pure SSR thin client, no LVGL |

> Standard / Pro / Max / Still share one firmware, separated at compile time by model macros and `sdkconfig`; the panel can be chosen per model in `hal_epd.h` (see "Selectable Screens" below). Max has no custom mainboard — it is built directly on the Good Display ESP32-133C02 dev board. Still uses the custom FrameFilmCommon mainboard with a fixed 7.09" dual panel.

## Open-Source Hardware Projects

Schematics, PCBs, BOMs, enclosures and production files are published on OSHWHub:

| Project | Description |
|------|------|
| [FrameFilm Standard](https://oshwhub.com/kiritro/project_ttfkoxxv) | Fridge magnet base model, E6 full-color V2 |
| [FrameFilm Spark Edition](https://oshwhub.com/kiritro/project_uaqmgawa) | Optimized circuit: NU1680 wireless charging, 32-pin 3.7" and 24-pin 1.54" E6 support, three hardware variants |
| [FrameFilm Dock](https://oshwhub.com/kiritro/project_pgrmtgch) | E-paper base (audio / HID / CDC) |
| [FrameFilm Passport NFC edition](https://oshwhub.com/kiritro/project_ydanphyj) | Derivative build of the Ark passport edition: ST25R3916 NFC, four buttons, four N16R8 mainboards (NFC / QI, standard / extended USB) |
| [Xiaoying FilmReader](https://oshwhub.com/kiritro/project_bppplpbn) | 3.97" monochrome e-paper reader derivative build |

**Derivative modules:**

| Module | Description |
|------|------|
| [E-Ink color E6 driver module](https://oshwhub.com/kiritro/project_wlvjnmls) | For 3.6 / 4 / 7.3 inch Waveshare and Good Display E6 color panels |
| [NU1680 wireless charging receiver](https://oshwhub.com/kiritro/project_tscyabux) | 5V / 1A, Qi compatible, 15×10×0.8 mm, optional reverse-current protection, MIT licensed |

> Mainboard design and firmware are maintained in this repository; OSHWHub projects are for fabrication and reproduction — BOM, assembly and fabrication parameters follow each project's attachments.

## Core Features

- **Color e-paper display**: image retention without power, no backlight, low power.
- **Image conversion**: multiple dithering algorithms convert photos into six-color frames, with single-image, multi-frame and animation support.
- **Multiple connections**: phones and the web use Bluetooth; Pro and Ark / Ink support WiFi; the Dock supports USB.
- **Mounting**: magnets on the back for fridge magnets, desktop stand for the Max album.
- **On-device UI and content apps** (Ark / Ink): five apps — photos, templates, clock, animation and passport — plus main menu, system settings, boot screen and sleep card; the n16r8 build adds wallet, tamago and woink, and both variants can build the Game Boy emulator; supports BLE remote keys (`0x4E`), time sync (`0x4D`) and live log streaming (`0x5E/0x5F`). Ink is an 8bpp pseudo-color UI skin sharing the same hardware and firmware project as Ark, selected at compile time.
- **NFC wallet** (Passport NFC edition / n16r8 variant only): the ST25R3916 provides NFC-A reading and card emulation; copy M1 UID and NTAG213/215/216 images, switch between multiple cards and create cards remotely over BLE; tapping a tag during deep sleep wakes the device straight into the wallet.
- **Dock as a PC peripheral** (Dock only): its buttons act as a PC keyboard, while USB enumerates an audio device and a virtual serial port for direct image upload.
- **Cloud delivery**: with Film-hub, images can be updated remotely or rotated on a schedule.

## Firmware Components

The three main firmware lines follow a one-way **`film_service` → `film_hal` → `film_sys`** layering; reverse dependencies are not allowed. `frame_film_info`, `frame_film_c3` and `blu_ink` share the same layering (`blu_ink` and C3 reuse the classic firmware sources and only replace the board / storage layer).

| Component | Responsibility | `frame_film` | `frame_film_ark` | `frame_film_dock` |
|------|------|:---:|:---:|:---:|
| `film_sys` | System init, logging, config, event bus | ✅ | ✅ | ✅ |
| `film_service` | BLE, file management, photo playback, parameter storage | ✅ | ✅ | ✅ |
| `film_hal` | E-paper, battery, LED, input, SD, USB | ✅ | ✅ | ✅ |
| `film_app` | App framework: scheduling, menu, settings, content apps | — | ✅ | — |
| `film_ui` | LVGL UI layer: page lifecycle, display pipeline, assets | — | ✅ | — |

> The Dock shares one command parser (`film_service/src/service_cmd.c`) between BLE and USB — new commands only need to be added there.

## Selectable Screens

Panels are not tied to a model: inside the model branch of `hal_epd.h`, set the target `EPD_SELECT_E6_*` to `1` and the others to `0`.

| Panel | Resolution | Panel ID | Macro | Driver |
|------|--------|---------|-----|------|
| 3.68" | 792×528 | 0x01 | `EPD_SELECT_E6_3_68_792_528` | `hal_epd_368.c` |
| 3.70" | 720×480 | 0x02 | `EPD_SELECT_E6_3_70_720_480` | `hal_epd_370.c` |
| 3.6" | 600×400 | 0x03 | `EPD_SELECT_E6_3_60_600_400` | `hal_epd_360.c` |
| 1.54" | 240×240 | 0x04 | `EPD_SELECT_E6_1_54_240_240` | — |
| 7.09" dual panel | 1200×1600 | 0x05 | `EPD_SELECT_E6_7_09_1600_1200` | `hal_epd_709.c` |
| 3.64" | 760×568 | 0x06 | `EPD_SELECT_E6_3_64_760_568` | `hal_epd_364.c`（Dock default） |
| 3.98" | 768×552 | 0x07 | `EPD_SELECT_E6_3_98_768_552` | `hal_epd_398.c` |
| 3.98" four-color | 768×552 | 0x08 | `EPD_SELECT_E4_3_98_768_552` | `hal_epd_398e4.c` |
| 3.97" monochrome | 800×480 | — | — | FilmReader uses SSD1677 (four-gray); no driver in this repo |

> `0x07` (SE0398 3.98") is a newly added option, disabled by default; set it to `1` to enable. It uses 4-wire SPI + DC and only fits the STD / Pro wiring (the Max has no DC pin).
> `0x08` (JD79665AA 3.98" four-color) only has black/white/yellow/red; ForFilm detects this panel and outputs four-color images automatically. A full refresh takes about 15 s, and it also only fits STD / Pro wiring.
> The 3.97" monochrome panel (SSD1677) is used by the Xiaoying FilmReader derivative build, which runs CrossMux firmware; none of the firmware projects here include its driver. See "Xiaoying FilmReader" below.
> The panel ID is returned to clients in the `0x42` response so they can correct the resolution; the client still identifies the model by the BLE advertising name (`0x02` is shared by Pro, Ark, Ink and Blu-Ink, so the name is required to tell them apart).
> `firmware/frame_film_c3` always uses `0x08` (JD79665AA four-color) and `firmware/blu_ink` always uses `0x02` (3.70" 720×480); neither has panel-selection macros.

## Hardware Specifications

### FrameFilm (Standard)

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 WROOM N16R8 |
| Display | Color e-paper 3.6" 600×400 (WFT driver) |
| Storage | TF card up to 32GB or built-in SD NAND |
| Connectivity | Bluetooth BLE 4.2 |
| Input | Rotary encoder with button |
| Battery | Li-ion 304040, 1.5 mm connector |
| Dimensions | Approx. 92 × 60 × 7 mm |
| Mounting | Rear magnets 2x12mm-1mm, 1x15mm-2mm |

### FrameFilm Pro

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 mini N4R2 |
| Display | Color e-paper 3.68" 792×528 (SE0368-C driver) |
| Storage | Built-in SD NAND |
| Connectivity | Bluetooth BLE 4.2 / WiFi |
| Input | Three buttons |
| Battery | Li-ion 244147 |
| Charging | Wireless charging (MagSafe compatible) |
| Dimensions | Approx. 90 × 59 × 5 mm |
| Mounting | Rear MagSafe magnet ring |

### FrameFilm Ink (E-paper Fridge Magnet)

Shares the hardware and firmware project (`firmware/frame_film_ark`) with the Ark passport edition, switched at compile time to the Ink e-paper fridge magnet UI skin (`CONFIG_FILM_UI_INK`). The UI uses 8bpp ColorFast pseudo-color: the background is drawn from the 55-color palette and the yellow card is the mono-diff live area; BLE name `FRAMEFILMINK-`.

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 N4R2 (4MB Flash / Quad PSRAM) or N16R8 (16MB Flash / Octal PSRAM) |
| Display | Color e-paper 3.70" 720×480 (panel ID `0x02`) |
| Storage | TF card with detect pin |
| Connectivity | Bluetooth BLE 4.2 (advertising name `FRAMEFILMINK-`) |
| Input | Three buttons (up / down / confirm, active low); the n16r8 NFC variant has four buttons (extra GPIO18 back key) |
| LED | WS2812 (white = disconnected, green = connected, red = low battery) |
| Battery | Li-ion with level detection |

### FrameFilm Max (Photo Album)

| Parameter | Spec |
|------|------|
| MCU | Good Display ESP32-133C02 dev board (ESP32-S3 N16R8, 16MB Flash / Octal PSRAM) |
| Display | Color e-paper 7.09" 1200×1600 dual panel |
| Storage | TF card |
| Connectivity | Bluetooth BLE 4.2 |
| Input | Three buttons |
| LED | No RGB LED |
| Battery | No battery level detection |

> Max has no in-house mainboard: the whole build sits on the Good Display ESP32-133C02 dev board. The self-designed-mainboard model is **FrameFilm Still**, built as model `FRAMEFILM_STILL` in `firmware/frame_film`.

### FrameFilm Still

Built on the custom FrameFilmCommon mainboard (ESP32-S3-WROOM-1-N16R8) with a fixed 7.09" 1200×1600 dual panel (panel ID `0x05`). Pinout follows netlist `Netlist_Common_2026-12-29` (identical to `hardware/model/FrameFilmCommon/pinmap.csv`).

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3-WROOM-1-N16R8 (16MB Flash / 8MB Octal PSRAM) |
| Display | Color e-paper 7.09" 1200×1600 dual panel (4-wire SPI: SCL48 / MOSI47 / MISO10 / RST12 / BUSY11, dual chip-select CSB_M=GPIO14 and CSB_S=GPIO21; DC/X 13 unused) |
| Storage | TF card (4-bit SDMMC, no detect pin) |
| Connectivity | Bluetooth BLE 4.2 |
| Input | Single key KEY (GPIO4, active low, single/long press; also the wake pin) |
| LED | One WS2812 (GPIO5) |
| Battery | Li-ion with level sensing (ADC GPIO6 / sample enable GPIO7) |
| Peripheral power | 3V3CTRL (GPIO9, high = power EPD/TF/audio) |
| Programming | USB-C + CH343P UART (GPIO43/44), plus native USB (GPIO19/20, unused by firmware) |
| Audio header | U6 10-pin FPC (AUDIO1~7), unused by firmware |

### FrameFilm Ark (Passport Edition)

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 N4R2 (4MB Flash / Quad PSRAM) |
| Display | Color e-paper 3.70" 720×480 (panel ID `0x02`) |
| Storage | TF card with detect pin |
| Connectivity | Bluetooth BLE 4.2 |
| Input | Three buttons (up / down / confirm, active low); the n16r8 NFC variant has four buttons (extra GPIO18 back key) |
| LED | WS2812 (white = disconnected, green = connected, red = low battery) |
| Battery | Li-ion with level detection |

> The n16r8 variant adds the ST25R3916 NFC (**NFC is compiled only for n16r8**) and uses four buttons; see "Passport NFC Edition (Derivative Build)" below.

### FrameFilm Dock (E-paper Base)

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 N16R8 (16MB Flash / Octal PSRAM) |
| Display | Color e-paper 3.64" 760×568 (panel ID `0x06`) |
| USB | Composite: UAC audio + HID keyboard + CDC virtual serial (VID/PID `0x303A`/`0x8000`) |
| Audio | ES8311 + NS4150B voice module (microphone + speaker) |
| Input | Three buttons (sent as PC keyboard key codes) |
| Connectivity | Bluetooth BLE 4.2 + USB |

### FrameFilm Blu-Ink

Independent board-level firmware (`firmware/blu_ink`): reuses the classic `frame_film` service / system layers and the 3.70" panel driver, replacing only the board HAL without modifying the classic firmware sources.

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3FH4R2 (4MB Flash + 2MB Quad PSRAM) |
| Display | Color e-paper 3.70" 720×480 (panel ID `0x02`) |
| Storage | External W25Q64 (8MB SPI NOR, FAT + wear levelling mounted at `/sdcard` instead of a TF card) |
| Connectivity | Bluetooth BLE 4.2 (advertising name `FRAMEFILMBLUINK-`) |
| Input | Single button GPIO0 (single click = next image; also the active-low wake pin, so holding it at power-up enters download mode) |
| LED | No WS2812 (LED API is a no-op) |
| Battery | ADC GPIO4, 100k / 200k divider (×1.5), with level detection |

### FrameFilm C3 (Experimental)

Standalone ESP32-C3 project (`firmware/frame_film_c3`) reusing the classic BLE / OTA / parameter / display scheduling and the JD79665AA row driver; currently a dev-board configuration, not yet verified on a real panel.

| Parameter | Spec |
|------|------|
| MCU | ESP32-C3 (4MB Flash, no PSRAM) |
| Display | 3.98" 768×552 four-color (JD79665AA: black / white / yellow / red only, panel ID `0x08`) |
| Storage | No TF card: dual flash banks keep only the last single frame v1 `.film` (212000 bytes) |
| Connectivity | Bluetooth BLE 4.2 (advertising name `FRAMEFILMC3`); WiFi disabled by default (upstream download path relies on PSRAM) |
| Input | Bare dev board: no buttons / LED / battery sensing by default (battery reports 255 = unknown) |
| Panel pins | Default MOSI 3 / SCK 4 / CS 5 / DC 6 / RST 7 / BUSY 10 (active low), configurable via menuconfig |
| Build | `idf.py build` (verified with Windows ESP-IDF 5.3.1; not in CI) |

### FrameFilmInfo (Information Screen Base)

Pure SSR thin client for the FrameFilmCommon mainboard (ESP32-S3-WROOM-1-N16R8): no LVGL, no on-device layout composition, uses a dedicated FFSP screen package; the SD card is only an optional cache.

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3-WROOM-1-N16R8 (16MB Flash / 8MB Octal PSRAM) |
| Display | GDEM075T41WT 7.5" 800×480 monochrome 1bpp (panel ID `0x09`, single-panel 4-wire SPI) |
| Connectivity | Bluetooth BLE 4.2 (advertising name `FRAMEFILMINFO`) |
| Input | Single button GPIO4 (click = next page / double click = previous page / long press = force sync; EXT0 wake) |
| SD card | 4-bit SDMMC, no detect pin; cache only, mount failure degrades to no-cache and never auto-formats |

## Xiaoying FilmReader (Derivative Build)

Xiaoying FilmReader is a **3.97 inch monochrome e-paper reader** built on the FrameFilm mainboard. It is a derivative build: the core circuit follows the FrameFilm mainboard, with adaptations mainly in the PCB panel, enclosure, front panel and final assembly. It has no touch and no backlight, only four buttons; its value lies in low-cost reproduction, firmware hacking and enclosure remixing.

**OSHWHub project (schematic / PCB / BOM / enclosure / front panel):** <https://oshwhub.com/kiritro/project_bppplpbn>

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 (16MB Flash / 8MB PSRAM) |
| Display | Monochrome four-gray 3.97" 800×480 (SSD1677) |
| Storage | SD card (4-bit SDMMC) |
| Input | Four buttons: UP / DOWN / CONFIRM+PWR / BACK |
| Charging | MagSafe wireless charging |
| Other | 32.768 kHz RTC crystal, WS2812 status LED, peripheral power cut in deep sleep |
| Mainboard config | Reuses the FrameFilm mainboard; solder pads P1 open / P2 open / P3 bridged |

- **Firmware**: built on [CrossMux](https://github.com/0x1abin/crossmux); the port for this device is at [kirmisaki/crossmux](https://github.com/kirmisaki/crossmux)
- **Flashing**: use the "serial flash" function of the [ForFilm web tool](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/) to write `firmware.factory.bin` from the OSHWHub attachments
- **Reproduction files**: the enclosure `FilmReader外壳.3mf` and `BOM_Board_FilmReader材料清单.xlsx` are attached to the OSHWHub project; the front panel is ordered as 0.8 mm acrylic, adhesive-backed, standard light-blocking, reverse printing
- **Community group**: 1103626779

> The mainboard design is shared with FrameFilm and follows this repository's GPLv3 license; the reader firmware and build files are maintained in the CrossMux repository and the OSHWHub project respectively.

## Passport NFC Edition (Derivative Build)

The Passport NFC edition is a derivative build based on the FrameFilm Ark passport edition: the core circuit, firmware and UI framework come from this repository, with adaptations mainly in the enclosure, front panel, NFC module and final assembly. Compared with the base Ark, it adds a full-featured ST25R3916 NFC chip and a back key, and standardizes on N16R8 mainboards.

**OSHWHub project (schematic / PCB / BOM / enclosure / front panel):** <https://oshwhub.com/kiritro/project_ydanphyj>

| Parameter | Spec |
|------|------|
| MCU | ESP32-S3 N16R8 (16MB Flash / 8MB Octal PSRAM) |
| Display | Color e-paper 3.70" 720×480 (E6 six-color) |
| NFC | ST25R3916 (**do not use ST25R3916B**), independent always-on 3.3V supply |
| Storage | TF card or SD NAND (either one) |
| Input | Four buttons: up 6 / down 4 / confirm 5 / back 18 (active low) |
| LED | WS2812 (white = disconnected, green = connected, red = low battery) |
| Battery | Li-ion with level detection |
| Charging | No on-board Qi on the NFC board; an external NU1680 module can be added (QI boards have it on-board) |
| Connectivity | Bluetooth BLE 4.2 |

- **NFC capabilities**: NFC-A reading and card emulation; for M1 only the UID, ATQA and SAK are copied/emulated (no sector data), while NTAG213/215/216 support full-page images; the wallet opens in emulation mode by default, double-clicking confirm opens the read page, and a tag tap during deep sleep wakes the device directly into the wallet, skipping the boot screen.
- **BLE card creation**: the host can remotely write card name, type, UID, ATQA/SAK, NTAG image and a 1-bit cover, and supports list / select / rename / delete.
- **Mainboards**: all four are N16R8, split by NFC and on-board Qi into NFC standard / NFC extended-USB / QI standard / QI extended-USB; the extended-USB boards fit the passport enclosure, and the QI boards are also used by the Xiaoying FilmReader.
- **Firmware**: use `firmware/frame_film_ark/`; **NFC is compiled only in the n16r8 variant, so the NFC edition must use n16r8**:

    ```bash
    cd firmware/frame_film_ark
    .\build.ps1 ark n16r8 flash COM15
    ```

- **Flashing / upgrades**: use the [ForFilm web tool](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/) for serial flashing or BLE OTA; n16r8 and n4r2 images are not interchangeable.
- **Limitations**: no NFC-B / NFC-F and no M1 sector reading/emulation; M1 emulates the card number only and cannot replace access cards that verify sector data; use it only with cards and scenarios you are authorized to use.

> Reproduction files and solder-pad settings (panel P1–P3, NFC power P4/P5, SPI / I²C selection) follow the OSHWHub project documentation.

## Project Structure

```
FrameFilm/
├── assets/                     # Assets
│   └── pic/                   # Product photos and renders
│
├── docs/                      # Documentation
│   ├── blecmd/                # BLE protocol docs
│   ├── datasheet/             # Chip and module datasheets
│   ├── film/                  # Film file format spec
│   ├── filmhub/               # Cloud frame service design
│   ├── filmagent/             # Voice interaction (FilmAgent) design and audio drivers
│   ├── hardware/              # Hardware specification docs
│   ├── knowledge/             # AI knowledge base (architecture / conventions / command reference)
│   ├── wifi/                  # WiFi feature notes
│   ├── ci-builds.md           # CI builds and releases (Ark/Ink, classic Pro, blu-ink, ForFilm Pages)
│   └── ARK_CHANGELOG.md       # Passport edition changelog
│
├── firmware/                   # Device firmware (ESP-IDF)
│   ├── frame_film/            # Fridge magnet / photo album (four models, selectable panel)
│   │   ├── components/
│   │   │   ├── film_service/  # Service layer
│   │   │   ├── film_sys/      # System layer
│   │   │   └── film_hal/      # Hardware abstraction layer
│   │   ├── main/              # Entry point
│   │   └── sdkconfig_*        # Per-model configs (std/pro/max/still)
│   ├── frame_film_ark/        # Ark passport / Ink e-paper fridge magnet (single model; app framework + UI layer)
│   ├── frame_film_dock/       # E-paper base (single model; BLE + USB)
│   ├── frame_film_info/       # Information screen base (single model; pure SSR thin client)
│   ├── frame_film_c3/         # FrameFilm C3 (ESP32-C3 + JD79665AA, experimental)
│   └── blu_ink/               # Blu-Ink (standalone board firmware reusing the classic service layer)
│
├── app/                        # Mobile apps
│   ├── android/                # Ark Android client (Kotlin communication core)
│   └── flutter_app/            # Ark Flutter client (current main UI)
│
├── hardware/                   # Hardware design
│   ├── pcb/                   # PCB schematics
│   └── model/                 # Enclosure 3D models (incl. FrameFilmCommon mainboard notes and pin map)
│
├── server/                     # Cloud services
│   └── filmhub/               # film-hub (LAN backend + admin frontend)
│       ├── backend/           # Backend API (FastAPI)
│       └── web/               # Web admin frontend
│
├── tools/                      # Developer tools
│   ├── ForFilm/               # Web frame manager (BLE / USB / serial)
│   ├── ForFilmOld/            # Legacy ForFilm archive
│   ├── wechart/               # WeChat mini program
│   ├── framefilm-dock-upload/ # Dock USB image upload tool
│   ├── convert/               # Photo conversion tool
│   ├── ci/                    # CI firmware manifests / mirror scripts
│   ├── ui-mockup/             # On-device UI mockups
│   ├── ui-assets/             # UI icon / boot image generation (incl. Ink-only icons)
│   ├── ui-fonts/              # UI font generation
│   ├── clock-font/            # Large clock digit font generation
│   ├── ark-font/              # Ark / Ink font generation
│   ├── ark-pass-editor/       # Passport profile editor
│   ├── ark-ui-simulator/      # Ark UI simulator
│   ├── epd-panel-lab/         # Panel experiment tooling
│   ├── epd-profile/           # Panel parameter profiles
│   ├── gb-test-roms/          # GB test ROMs and reference screens
│   ├── info-ui-mockup/        # Information screen UI mockup
│   ├── nfc_epd_probe/         # NFC passive e-paper probe
│   ├── pn7160-test/           # PN7160 NFC test
│   ├── wifi-transfer-tests/   # WiFi direct transfer tests
│   └── film_viewer/           # film file viewer
│
├── .github/workflows/          # CI: ark-builds / frame-film-builds / bluink-builds / forfilm-pages
│
├── AGENTS.md                   # AI development guide
├── README.md                   # Chinese README
├── README.en.md                # English README
└── LICENSE                     # License
```

## Quick Start

### Firmware Development

There are six firmware projects. **Only `frame_film` requires model configuration** (swap sdkconfig + set the model macro + pick a panel). `frame_film_ark` (Ark passport / Ink e-paper fridge magnet, single model, with 4MB/Quad and 16MB/Octal storage variants) builds out of the box — see below for switching variants. `frame_film_dock` (base, single model), `frame_film_info` (information screen, single model), `blu_ink` (standalone board) and `frame_film_c3` (ESP32-C3 experimental) build and flash directly.

> The app framework and UI layer (LVGL + app layer) **exist only in `frame_film_ark`** (shared by the Ark and Ink UI skins); `frame_film` is the classic firmware without app or UI layers.

The following steps configure **`frame_film` (four models)**:

1. **Requirements**
   - ESP-IDF v5.5.4 (matching the repository CI)

2. **Select the target model and panel**
   - Replace `sdkconfig`: copy `firmware/frame_film/sdkconfig_<model>` to `sdkconfig`
   - Set the device model macro: edit `firmware/frame_film/components/film_sys/inc/sys_cfg.h` and enable exactly one model macro
   - Select the panel: edit `firmware/frame_film/components/film_hal/inc/hal_epd.h`, set the target `EPD_SELECT_E6_*` to 1 and the others to 0 inside the corresponding model branch

   | Model | sdkconfig to use | `sys_cfg.h` macro | Default panel |
   |------|--------------------|--------------|---------|
   | Standard | `sdkconfig_std` | `FRAMEFILM_STD` | 3.6" 600×400 |
   | Pro | `sdkconfig_pro` | `FRAMEFILM_PRO` | 3.68" 792×528 |
   | Max (photo album, Good Display ESP32-133C02 dev board) | `sdkconfig_max` | `FRAMEFILM_MAX` | 7.09" 1200×1600 dual panel |
   | Still (custom FrameFilmCommon mainboard) | `sdkconfig_still` | `FRAMEFILM_STILL` | 7.09" 1200×1600 dual panel |

   See the "Selectable Screens" table above for optional panels and their macros.

   You can also skip editing headers and let the build script / presets select the model and hardware variant (recommended):

   ```bash
   cd firmware/frame_film
   .\build.ps1                          # Pro n4r2 (default)
   .\build.ps1 pro n16r8 flash COM15    # Pro n16r8
   .\build.ps1 std                      # Standard (n16r8 only)
   .\build.ps1 max                      # Max photo album (n16r8 only)
   .\build.ps1 still                    # Still (n16r8 only)
   ```

   Manual equivalent:

   ```bash
   cd firmware/frame_film
   cp sdkconfig_std sdkconfig   # Example: Standard; same for Pro/Max/Still
   ```

3. **Build**
   ```bash
   idf.py build
   ```

4. **Flash**
   ```bash
   idf.py flash monitor
   ```

#### Flashing with the ForFilm Web Tool (No ESP-IDF Required)

ForFilm's "Settings → Serial flash · full firmware" writes to flash directly through the browser's Web Serial API, equivalent to `idf.py flash`. It is faster than BLE OTA and can also write the bootloader and partition table (OTA only writes the app partition).

1. Open the [ForFilm web tool](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/). For local use, see [tools/ForFilm/README.md](tools/ForFilm/README.md) (serve statically with `tools` as the root).
2. Use desktop Chrome / Edge (Web Serial is not supported in Safari or Firefox) and connect the device over USB.
3. Go to "Settings → Serial flash", click "Detect port" and select the device's COM port.
4. Click "Select firmware files":
   - Separate files: select `bootloader.bin`, `partition-table.bin`, `ota_data_initial.bin` and `frame_film.bin` from `build/` at once; offsets are matched automatically by filename (0x0 / 0x8000 / 0x29000 / 0x30000).
   - Full image: select a single merged image produced by `idf.py merge-bin`; the page detects it and writes from 0x0.
5. Keep the default baud rate 460800 (optionally "Erase flash first") and click "Start".
6. The device resets after flashing; reconnect Bluetooth afterwards.

> Close programs that hold the serial port (such as `idf.py monitor`) before flashing. When selecting only the app image, do not enable "merged image", otherwise it is written from 0x0 and overwrites the bootloader.
> `build/` artifacts from `frame_film_ark`, `frame_film_dock`, `frame_film_info`, `blu_ink` and `frame_film_c3` can also be flashed through this page.

**Passport edition / Dock:**

```bash
cd firmware/frame_film_ark   # Ark FRAMEFILMARK / Ink FRAMEFILMINK (3.70" 720×480; n16r8 = four buttons + NFC)
.\build.ps1 ink n4r2                     # Ink e-paper fridge magnet UI + n4r2: 4MB Flash / Quad PSRAM (default)
.\build.ps1 ink n16r8 flash COM15        # Ink e-paper fridge magnet UI + n16r8 (NFC)
.\build.ps1 ark n4r2                     # Ark classic passport UI + n4r2
.\build.ps1 ark n16r8 flash COM15        # Ark classic passport UI + n16r8 (NFC)

cd firmware/frame_film_dock  # E-paper base FRAMEFILMDOCK (3.64" 760×568)
idf.py build flash monitor

cd firmware/frame_film_info  # Information screen base FRAMEFILMINFO (7.5" 800×480 mono)
.\build.ps1

cd firmware/blu_ink          # Blu-Ink FRAMEFILMBLUINK (3.70" 720×480)
idf.py build flash monitor

cd firmware/frame_film_c3    # FrameFilm C3 (ESP32-C3, 3.98" four-color, experimental)
idf.py build
```

> `frame_film_ark` ships four configs — `sdkconfig_{ink,ark}_{n4r2,n16r8}` — switched with `build.ps1 <ink|ark> <n4r2|n16r8>` or VS Code's `ESP-IDF: Select project configuration` (presets `ink-n4r2` / `ink-n16r8` / `ark-n4r2` / `ark-n16r8`); `ink` is the Ink e-paper fridge magnet UI and `ark` the classic Ark passport UI. `frame_film_dock` has a single `sdkconfig`. They require no model / panel macros. **NFC is compiled only in the n16r8 variant.**

#### Using the VS Code ESP-IDF Extension

The repository includes `.vscode/settings.json` (IDF path already configured):

1. Install the **Espressif IDF** extension from the VS Code marketplace
2. Open the project: File → Open Folder → choose `firmware/frame_film` (or `firmware/frame_film_ark` for the passport edition, `firmware/frame_film_dock` for the Dock)
3. Configure the model: same as the command line (swap `sdkconfig` + set the model macro in `sys_cfg.h`) — **only `frame_film` needs this; skip it for `frame_film_ark` / `frame_film_dock`**
4. Select the target chip: click the chip icon in the status bar and choose **esp32s3**
5. Passport edition config: Command Palette → **`ESP-IDF: Select project configuration`** → `ink-n4r2` (default) / `ink-n16r8` / `ark-n4r2` / `ark-n16r8`; build directories are `build_<ui>_<variant>`
6. Select the serial port: click the **COM port** in the status bar
7. Build: click the **build icon (flame)** in the status bar, or press `Ctrl+E` then `B`
8. Flash: click the **flash icon**, or press `Ctrl+E` then `F`
9. Monitor: click the **monitor icon**, or press `Ctrl+E` then `M` (`Ctrl+]` to exit)

> The first build takes a while — that is normal. If you change the port or chip, just reselect it in the status bar.

### Mobile App (Passport Edition)

The current Ark mobile client is the **Flutter** project (`app/flutter_app/`), reusing the Kotlin BLE / WiFi Direct core in `app/android/` without a WebView:

- Six pages: Connect, Frame, Film, Animation, Passport, Settings
- Two visual themes: ForFilm warm rounded, and Arknights PRTS charcoal / cool blue
- After connecting, BLE handles control and status, while images / animations / passport / OTA transfer over a temporary WiFi Direct link

Build, verification scope and signing are documented in [app/flutter_app/README.md](app/flutter_app/README.md) and [docs/ci-builds.md](docs/ci-builds.md).

### Dock USB Image Upload

The Dock enumerates as a virtual serial port when plugged into a PC, so the bundled script can upload images directly:

```bash
# Upload one image (auto port detection → handshake → convert → upload → read-back verify)
python tools/framefilm-dock-upload/scripts/dock_upload.py photo.jpg

# List / verify film files already on the device
python tools/framefilm-dock-upload/scripts/dock_upload.py --list
```

See [tools/framefilm-dock-upload/SKILL.md](tools/framefilm-dock-upload/SKILL.md) for all options and troubleshooting.

### Photo Conversion

#### ForFilm
The ForFilm web tool supports:

- **Format conversion** - convert ordinary photos into .Film files
- **Bluetooth** - connect to FrameFilm devices over BLE for control and file transfer
- **USB** - connect to the Dock's virtual serial port for configuration and upload
- **Serial flashing** - flash firmware directly from the browser (esptool)
- **OTA** - update device firmware over the air
- **Dithering controls** - adjust conversion parameters and dithering in real time
- **Advanced color** - Ark / Ink support 46 / 55-color indexed output; Pro / Ark / Ink support SZ enhancement; connects to classic three models, Ark / Ink, Blu-Ink, FrameFilm C3 and Dock

**Online tool (GitHub Pages):**
👉 [FrameFilm Web Tool](https://kirmisaki.github.io/FrameFilm/tools/ForFilm/)

#### WeChat Mini Program

The FrameFilm WeChat mini program makes it easy to manage and transfer photos from a phone:

- **Bluetooth** - connect to FrameFilm devices
- **Frame management** - manage multiple devices
- **Photo transfer** - upload from the gallery or shoot directly and send to the device
- **Freehand drawing** - draw on the phone and send it to the display

**Scan the mini program code to try it.**
![Mini program QR](assets/pic/wechartQR.png)

#### Film-hub (Self-hosted Frame Service)

A self-hosted LAN frame service providing WiFi content push, template rendering and remote management:

- **Device management** - heartbeat registration and claiming, live battery / online status and configuration
- **Album management** - batch photo upload, server-side conversion into film files
- **Template engine** - built-in calendar / weather / memo / countdown templates, with drag-and-drop customization
- **Rotation streams** - schedule multiple templates (relative or absolute time), devices fetch updates on a timer
- **AI integration** - chat-driven template generation, AI image generation

**Stack:** FastAPI + SQLite + Vue 3, single-machine LAN deployment.

- Design docs: [docs/filmhub/](docs/filmhub/) (requirements and technical design)
- Backend: `server/filmhub/backend/` ｜ Web frontend: `server/filmhub/web/`

#### FilmAgent (Research / Design)

A voice interaction direction for the Dock: spoken conversation drives e-paper content generation, reusing the Film-hub backend. Currently in the design and audio-driver stage — see [docs/filmagent/](docs/filmagent/).

## Development Guide

See each module's README for details:

- [Firmware](firmware/README.md) - ESP32 firmware development
- [AI development guide](AGENTS.md) - layering rules, model/panel matrix, BLE command reference, pitfalls
- [Flutter app](app/flutter_app/README.md) - pages, dual themes and WiFi Direct transfer
- [Ark Android communication core](app/android/README.md) - Kotlin BLE / P2P implementation
- [Hardware design](hardware/README.md) - PCB and enclosure files
- [Tools](tools/README.md) - ForFilm web tool and helper scripts
- [WeChat mini program](tools/wechart/README.md) - mini program source
- [CI builds and releases](docs/ci-builds.md) - CI artifacts, manifests and signing
- [Film-hub](docs/filmhub/) - frame cloud service requirements and design

Technical documentation:

- [docs/blecmd/](docs/blecmd/) - BLE protocol
- [docs/datasheet/](docs/datasheet/) - chip and module datasheets
- [docs/film/](docs/film/) - Film file format
- [docs/filmhub/](docs/filmhub/) - cloud frame service requirements and design
- [docs/filmagent/](docs/filmagent/) - voice interaction design and audio drivers
- [docs/hardware/](docs/hardware/) - hardware specifications
- [docs/knowledge/](docs/knowledge/) - AI knowledge base (architecture / conventions / command reference)
- [docs/wifi/](docs/wifi/) - WiFi feature notes

## Disclaimer

FrameFilm is an open-source learning and hobby project. All source code, hardware designs, documentation and materials are provided "as is" for learning, research and non-commercial reference.

- No warranty of any kind, express or implied, is provided, including but not limited to merchantability, fitness for a particular purpose, or non-infringement.
- Users must assess and bear all risks and consequences arising from the use of these materials (including firmware flashing, circuit fabrication, battery connection, magnetic mounting and wireless charging); the authors and contributors are not liable for device damage, data loss, personal injury or property loss caused by improper operation, hardware differences or component batch variation.
- This project involves Bluetooth, WiFi and cloud services; users must comply with local laws, regulations and radio rules and must not use it for any illegal purpose.
- Any act performed by users based on this project's code or materials (including copying, modification, distribution, commercial use or derivative development) that infringes third-party rights (such as intellectual property, trademarks, patents, likeness or privacy) or causes other disputes is the sole responsibility of the user; the authors and contributors accept no liability.
- Product photos, renders and brand names are for reference only and do not constitute any commercial commitment or quality guarantee.

Using this project means you have read and agree to the above terms.

## License

This project is licensed under the [GNU General Public License v3.0 (GPLv3)](LICENSE).

## Acknowledgements

- [ESP-IDF](https://github.com/espressif/esp-idf) - ESP32 development framework
- [LVGL](https://lvgl.io/) - on-device UI graphics library
- [Flutter](https://flutter.dev/) - mobile app framework
