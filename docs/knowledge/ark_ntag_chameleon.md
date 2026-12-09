# Chameleon Ultra 的卡槽设计如何用在 Ark 上

本分支为测试修改。Ark N16R8 固件构建、相关主机测试和 ForFilm 模拟蓝牙测试已通过。Ark 实机验证待完成。

本次对照以 FrameFilm 的 `35cd7c7` 为固件基线，Chameleon Ultra 的 `6009a5f` 为上游样本。Ark 现有的 16 张卡、卡片封面、常驻模拟和 ForFilm 管理可以继续使用。两者最值得共用的设计是把“收藏的卡”“正在模拟的镜像”和“什么时候保存”分开。[FrameFilm 基线](https://github.com/Rafael-Ikaros/FrameFilm/tree/35cd7c786b15ccd2167342867994fd58e43828c0/firmware/frame_film_ark) · [Chameleon Ultra 固件树](https://github.com/RfidResearchGroup/ChameleonUltra/tree/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware)

## 上游怎样运行

上游把升级用的 bootloader、Nordic SDK 和应用固件分目录。应用启动时初始化 USB CDC、BLE 和卡模拟，再挂接命令帧回调。读卡器和标签模拟分别放在 `rfid/reader` 与 `rfid/nfctag`。在 Ark 上，ForFilm 沿用现有 BLE 帧，设备按键走 app 事件，两条路径最终都调用同一个逐卡设置函数。[上游应用入口](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/app_main.c#L1138-L1160) · [上游 RFID 目录](https://github.com/RfidResearchGroup/ChameleonUltra/tree/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid) · [Ark 卡包实现](../../firmware/frame_film_ark/components/film_app/apps/wallet/app_wallet.c)

| 上游机制 | Ark 的对应实现 |
| --- | --- |
| 八个卡槽，每槽分别记录 HF、LF 类型和启用状态，设备单独记录活动槽。不同卡型注册自己的加载和保存函数。 | Ark 按卡 ID 管理 16 张卡，当前卡和卡的内容分开保存。现有屏幕能同时显示名称、封面、卡型和写入模式，设备键和 ForFilm 共用一次设置操作。[上游卡槽定义](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid/nfctag/tag_emulation.h#L13-L75) |
| 切槽时暂停感应，保存旧卡，装载新卡，再恢复感应。保存回调决定是否落盘，固件用 CRC 跳过内容相同的 Flash 记录。 | Ark 在结束模拟前冻结并捕获持久卡的最后一次写入。射频工作区在 RAM，卡包在 SD。短暂移开手机不会切卡，临时改动保留到会话结束。[上游切槽](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid/nfctag/tag_emulation.c#L592-L606) · [上游保存路径](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid/nfctag/tag_emulation.c#L267-L300) |
| NTAG 的写入策略由卡型固件处理。普通写入、拒写和 Shadow 分别对应保存修改、拒绝写入和只改变当前工作镜像。Shadow 模式的保存回调会跳过镜像。 | 第一版的持久可写、只读、临时可写分别覆盖这三种使用体验。Ark 的 BLE 模式值和卡库格式由 Ark 自己定义。[上游 NTAG 模式定义](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid/nfctag/hf/nfc_mf0_ntag.h#L51-L67) · [上游 Shadow 保存逻辑](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid/nfctag/hf/nfc_mf0_ntag.c#L1263-L1281) |

## 墨水屏、按键和休眠

Chameleon Ultra 运行在 nRF52840 上，使用 LED 指示活动槽。Ark 运行 ESP-IDF，ESP32-S3 通过 SPI3 驱动 ST25R3916。复用上游卡槽的行为即可，射频时序、按键、显示和睡眠继续由 Ark 自己的驱动负责。ST25R3916 提供 13.56 MHz NFC 前端，Chameleon 的 125 kHz LF 路径单独依赖硬件。[上游板级模式及指示灯](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/firmware/application/src/rfid_main.c) · [ST25R3916 官方资料](https://www.st.com/en/nfc/st25r3916.html)

- **贴手机时**，ST25R3916 的模拟任务在 RAM 中处理用户页读写。射频应答不等待墨水屏或 SD。
- **切卡或改模式时**，app 任务处理设备键和 BLE 命令。按键切卡会先写回旧卡尚未保存的持久写入，再启动新卡模拟。用于记住选卡位置的 SD 写入会合并到之后。界面在射频切换后加载封面并刷新。退出卡包去看学生证也能继续模拟当前卡。
- **休眠时**，app 先收尾读卡并保存持久修改，再以只读镜像准备 NFC 场唤醒。下次正常启动按卡的已保存模式恢复。持久模式的射频写入确认早于 SD 保存，突然断电可能丢失最近一批写入。
- **开机和唤醒时**，HAL 和服务层准备好后，Ark 先恢复当前卡模拟，再启动应用和 UI。配置为开机直启图片时，NFC 也能先于墨水屏首帧就绪。贴卡唤醒会直接进入可用的卡包，卡包不可用时继续正常启动。

## 普通 NTAG 内容交换

ForFilm 可以创建文本卡和 HTTP(S) 网址卡，也可以用标准二进制 `.ndef` 文件交换内容。NTAG213、215、216 的 CC 数据区分别为 144、496、872 字节。界面的剩余容量计入实际记录头和 TLV 开销，中文按 UTF-8 字节计。文件中的记录可恢复到容量足够的其他型号，卡名、封面和写入模式属于 Ark 卡片本身。[NXP CC 容量表](https://docs.nxp.com/bundle/NTAG213_215_216/page/topics/capability_container_cc_bytes.html) · [Android NdefMessage](https://developer.android.com/reference/android/nfc/NdefMessage)

卡库存档和正在模拟的内容可以分别导出。在临时模式下，用手机把 A 写成 B，导出存档会得到 A，导出当前会话会得到 B。分片传输期间如果手机又改写了内容，ForFilm 会核对整条消息的校验值并提示重试。[Ark BLE 协议](../blecmd/blecmd_protocol.md#4204-nfc_wallet_ctrl-0x66---卡库管理)

「备份卡片」会下载包含卡名、型号、写入模式和存档 NDEF 的 `.arkntag` 文件。把文件导入 ForFilm 后，可以先核对这些资料，再恢复为一张新卡。设备在一次 SD 保存中提交内容和模式，封面可在恢复后添加。[Ark 卡包文档](nfc_wallet.md#1141-0x63-nfc_card_begin下行)

已有普通 NTAG 可在 ForFilm 的卡片列表中选择「编辑存档 NDEF」，用新文本、HTTP(S) 网址或 `.ndef` 文件替换存档 NDEF。卡片沿用原名称、封面和写入模式，选卡位置也保留。编辑当前卡并成功替换内容后，手机重新贴卡可读到新内容。包含专用 TLV 的布局会被拒绝。 [更新内容协议](../blecmd/blecmd_protocol.md#4201-卡片类型与内容长度)

Ark 在读卡结果页预览首条 UTF-8 文本或 HTTP(S) 网址。贴一张实体 NTAG 后，可在墨水屏上核对内容，再决定复制进卡包还是按返回键继续扫描。

模拟页的底部状态行也能预览当前 NTAG 的存档文本或 HTTP(S) 网址。持久写入成功落盘后会更新这一行，临时会话仍显示原存档。保存失败或 NFC 关闭等状态优先显示。

## 向实体 NTAG 写入 NDEF

Chameleon Ultra 提供实体标签读写页操作，模拟卡的数据区则由独立命令管理。Ark 将实体写入做成卡包操作。用户选定普通 NDEF 后，设备沿用读卡端的 NTAG21x 型号识别，再由读卡任务把消息写入目标标签。[Chameleon Ultra 的实体标签写页入口](https://github.com/RfidResearchGroup/ChameleonUltra/blob/6009a5fb8adbb92d3efb548eaac9e501bd179801/software/script/chameleon_cli_unit.py#L4144) · [Ark 卡包](../../firmware/frame_film_ark/components/film_app/apps/wallet/app_wallet.c)

实体写入会核对应答位数和状态值。NXP 的标签写入应答为 4 位，ST 的 RFAL Type 2 Tag 实现也检查这一点。Ark 的专用写入入口分别识别 ACK、NAK、超时和无效应答。[Ark 读卡驱动](../../firmware/frame_film_ark/components/film_libs/st25r3916_lib/src/st25r3916_pcd.c) · [NXP NTAG21x §9.3 与 §10.4](https://www.nxp.com/docs/en/data-sheet/NTAG213_215_216.pdf#page=33) · [ST RFAL Type 2 Tag 写入实现](https://github.com/stm32duino/NFC-RFAL/blob/main/src/rfal_t2t.cpp#L133-L156)

在卡包选中有 NDEF 的卡，双击确认进入读卡页，再贴上自己的空白、可写 NTAG213、215 或 216。屏幕显示「下键写卡」时，按下键核对来源卡名、标签型号、尾号和消息长度，再按确认。设备重新选中同一标签，并检查 NDEF 数据区容量和访问状态。写入后回读已修改的页，核对通过才显示成功。结束后恢复当前卡的模拟。[NXP CC 数据区与访问位](https://docs.nxp.com/bundle/NTAG213_215_216/page/topics/capability_container_cc_bytes.html) · [Ark 实体写入与回读](../../firmware/frame_film_ark/components/film_app/apps/wallet/wallet_ntag_writer.c)

上板先验证成功写入并用手机读回，再确认换标签、容量不足和只读目标均不写入。中途移开标签时，重新贴回并用相同内容尝试恢复。如果 EEPROM 写入过程中掉场损坏了用户页，标签可能需要用手机重新格式化。

## 上板验收与后续

在 ForFilm 建一张内容为 `A` 的 NTAG 文本卡，另建一张网址卡供切换。用手机 NFC 应用把文本改为 `B`，按下表核对。三行可以用同一张文本卡按顺序完成。设备端短按确认键可以切模式，ForFilm 刷新卡包后应显示相同设置。

| 模式 | 手机写入后再读 | 切到网址卡，再切回文本卡 |
| --- | --- | --- |
| 只读 | 手机报告写入失败，仍读到 `A` | 读到 `A` |
| 临时可写 | 读到 `B`。此时 ForFilm 的「导出存档」应得到 `A`，「导出当前会话」应得到 `B` | 读到 `A` |
| 持久可写 | 读到 `B` | 读到 `B`。正常休眠唤醒后再读一次，预期仍为 `B` |

另选一张有 NDEF 内容的 NTAG，点击「备份卡片」，再从「恢复 Ark 备份」导入该文件。在设备与 ForFilm 上核对新卡名称、型号和模式，用手机读一次以确认内容。

对比按键切卡时，选两张 NDEF 内容不同的卡。按上、下键后移开手机再贴卡，核对屏幕最终显示和手机读到的是同一张卡。可用测试固件日志 `key switch ready` 记录 app 处理到射频就绪的时间，再实际观察手机重新识别和墨水屏刷新。天线留待实机单独测量。

验收读卡预览时，用手机 NFC 应用给一张可写 NTAG 写入 `Hello Ark`，再用 Ark 读卡。确认预览文字正确，卡包数量在按确认键前保持原值。再用 HTTP(S) 网址卡和一张空 NTAG 重复确认。
