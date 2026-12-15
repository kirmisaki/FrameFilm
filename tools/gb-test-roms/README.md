# GB 测试 ROM

用于验证 `firmware/frame_film_ark`（n16r8 / n4r2）里的 GB 模拟器（`film_app/apps/gb` + peanut-GB 内核）。

**全部为公开发布的 homebrew / 测试 ROM，不含任何商业游戏。** 需要跑商业游戏请自备合法卡带转储。
ROM 文件不入库（见根目录 `.gitignore`），本目录只提交这份说明与 `preview/` 下的参考图。

## 清单

| 文件 | 大小 | 卡带类型 | 作用 |
|---|---|---|---|
| `01-dmg-acid2.gb` | 32K | ROM ONLY | **PPU 正确性基准**：应显示笑脸 + `HELLO WORLD!`。五官错位、行错位、上下颠倒说明行回调或行内偏移算错 |
| `02-blargg-cpu-instrs.gb` | 64K | MBC1 | CPU 指令集自检，屏幕逐项打 `01:ok … 10:ok`，全 ok 才算指令层正确 |
| `03-blargg-instr-timing.gb` | 32K | MBC1 | 指令时序自检（比 02 更敏感），通过显示 `Passed` |
| `10-kupman.gb` | 32K | ROM ONLY | 最小可玩游戏（吃豆人 clone），验证方向键 + Start |
| `11-snake.gb` | 32K | ROM ONLY | 贪吃蛇，验证方向键连按与差分刷新 |
| `12-eldueloroso.gb` | 64K | MBC1+RAM+BATT | 完整体量的 homebrew 射击游戏，验证 A/B/Start 全部按键 |
| `13-carazu.gb` | 256K | MBC1+RAM+BATT | 平台跳跃，验证 MBC1 banks 切换（>32K ROM 必需） |
| `14-deadeus.gb` | 1M | MBC5+RAM+BATT | 1MB 大 ROM + MBC5 银行切换，压测 PSRAM 里的 ROM 缓冲与映射 |

## 参考画面（`preview/`）

`preview/*.png` 是 720×480 的 1bpp 图，内容为「准确模拟器跑出来的 160×144 画面 → 按固件规则二值化 `(像素 & 3) >= 2` 判黑 → 3x 放大、居中」。**这就是刷进去之后屏幕上应该长出来的样子**，可以直接拿设备屏幕对照：

- 画面内容对不上（错位 / 缺行 / 花屏）→ 查 `gb_lcd_draw_line` 回调、`GB_SCALE`、`GB_OX` / `GB_OY`
- 内容对但明暗整体反了 → 二值化阈值或 palette 索引方向
- 只有中间一小块有内容、四周空白 → 正常，480×432 只占 720×480 的中间区域

`preview/_contact-sheet.png` 是 8 张拼在一起的速查图。

## 建议顺序

1. **`01-dmg-acid2.gb`** —— 只跑这一个就能判断渲染链是否可信。
2. **`10-kupman.gb`** —— 最小游戏，确认进游戏、画面持续刷新、方向键有反应。
3. **`12-eldueloroso.gb`** —— 确认 A/B/Start 三个键都能到设备。
4. **`13-carazu.gb` → `14-deadeus.gb`** —— 确认 MBC1 / MBC5 银行切换（小 ROM 全绿、大 ROM 花屏基本就是卡带映射的锅）。
5. **`02` / `03`** —— 这两项在真机上很慢（要逐条指令跑完整套测试），只在怀疑 CPU 层有问题时跑。

## 上传

ForFilm → 蓝牙遥控 → **上传游戏** → 多选文件。落盘路径 `/sdcard/gb/<原文件名>`，设备端主菜单「游戏」里即可看到。

限制（来自固件与传输链路）：

- 扩展名必须是 `.gb` / `.gbc`，否则不会被列表扫到
- 文件名只允许 `A-Za-z0-9`、空格、`.`、`_`、`-`，其它字符会被替换成 `_`
- 单文件 ≤ 4MB（`GB_ROM_BYTES_MAX`）
- 列表最多 48 个 ROM，文件名 ≤ 63 字符

## 已知限制

- **CGB 独占卡带不支持**：头部 `0x143 == 0xC0` 的 ROM 会直接报 `CGB ONLY ROM` 并拒绝进入（DMG 内核跑不出来，进去只会花屏）。本清单全部是 DMG 兼容或 DMG/CGB 双兼容。
- **电池存档不持久**：cart RAM 每次进游戏都会清零，`12/13/14` 的存档断电即丢（游戏内保存仍有效，退出 app 后就没了）。
- **4 级灰度压成 1bit**：`(src & 0x03) >= 2` 判黑，即浅灰→白、深灰→黑。想改观感调 `app_gb.c` 里 `gb_blit_frame()` 的阈值。
- **不支持实时时钟**：MBC3+RTC 卡带的时间相关功能不可用。

## 来源

| 文件 | 来源 | 许可 |
|---|---|---|
| `01-dmg-acid2.gb` | https://github.com/mattcurrie/dmg-acid2 （v1.0 release） | 作者公开发布，用于模拟器开发验证 |
| `02` / `03` | https://github.com/retrio/gb-test-roms （blargg 测试 ROM 社区镜像） | blargg 公开发布，可自由用于模拟器测试 |
| `10-kupman.gb` | https://github.com/dubvulture/gbdev | 开源（Homebrew Hub 标注 Open Source） |
| `11-snake.gb` | https://github.com/Yvar-deGoffau/GBSnake | WTFPL-2.0 |
| `12-eldueloroso.gb` | https://github.com/ajgalan/el-dueloroso （v1.2 release） | GPL-3.0 |
| `13-carazu.gb` | https://github.com/mholtkamp/carazu | GPL-3.0-or-later |
| `14-deadeus.gb` | Homebrew Hub `deadeus`（izma，GB Studio 制作） | 免费发布，无明示许可 |

`14-deadeus.gb` 经 [Homebrew Hub](https://hh.gbdev.io)（GBDev 社区维护的 homebrew 数据库）下载，仅作本地测试用途。
