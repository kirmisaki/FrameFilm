# Chameleon Ultra 的卡槽设计如何用在 Ark 上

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
- **切卡或改模式时**，app 任务处理设备键和 BLE 命令，确认卡 ID 并更新模拟。UI 任务只在操作结果或保存错误状态变化时接收新的卡包快照。退出卡包去看学生证也能继续模拟当前卡。
- **休眠时**，app 先收尾读卡并保存持久修改，再以只读镜像准备 NFC 场唤醒。下次正常启动按卡的已保存模式恢复。持久模式的射频写入确认早于 SD 保存，突然断电可能丢失最近一批写入。

## 建议的下一版

1. **先补齐日常 NDEF 使用。** 在现有文本建卡入口增加网址记录，在 ForFilm 显示所选型号按 CC 声明可用的 NDEF 空间，计入 TLV 和记录头开销。验收用同一段文本和一个网址，在手机与 ForFilm 之间读回，再测一个接近上限的记录。[NXP NTAG21x 内存组织](https://docs.nxp.com/bundle/NTAG213_215_216/page/topics/memory_organization.html)
2. **做单卡导出和还原。** 复用卡 ID 和用户页格式，为普通 NTAG 提供备份，带上型号和写入模式。导出持久卡时先取最新已确认的数据，导出临时卡时明确选择原始内容或本次临时内容。验收用两张不同模式的测试卡，分别导出、恢复，确认内容与模式跟随各自的卡。
3. **再用实测决定切卡反馈。** 记录按键到新卡可被手机读出、按键到墨水屏显示新卡两个时间。若显示明显滞后，可在 RF 切换成功后通过现有 LED 给一次反馈。屏幕只需显示最终卡名及模式。NFC 天线另行测量。
