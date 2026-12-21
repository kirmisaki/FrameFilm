#ifndef __SERVICE_BLE_H__
#define __SERVICE_BLE_H__

#ifdef __cplusplus
extern "C"{
#endif

/*********************************************************************
 * INCLUDES
 */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*********************************************************************
 * MACROS
 */
#define SYS_OS_PRI_BLE_TASK            (8)
#define SYS_OS_SIZE_BLE_TASK           (4096)
#define SYS_OS_NAME_BLE_TASK           "ble_task"

#define BLE_CMD_HEAD                   (0x55)
#define BLE_CMD_LEN_MIN                (4)

// 通道定义
// FILM文件传输 传输逻辑 START->FILENAME->FILELEN->FILEDATA-> STOP->END
#define BLE_FILM_TRANS_CH_FILE_NAME                    (0x00)
#define BLE_FILM_TRANS_CH_FILE_LEN                     (0x01)
#define BLE_FILM_TRANS_CH_FILE_DATA                    (0x02)
#define BLE_FILM_TRANS_CH_FILE_START                   (0x03)
#define BLE_FILM_TRANS_CH_FILE_STOP                    (0x04)
// FILM文件管理               
#define BLE_FILM_TRANS_CH_FILE_DELETE                  (0x05) // 删除id对应的文件
#define BLE_FILM_TRANS_CH_FILE_LIST                    (0x06) // 查询文件列表
#define BLE_FILM_TRANS_CH_FILE_DISPLAY                 (0x07) // 显示id对应的文件
#define BLE_FILM_TRANS_CH_FILE_DISPLAY_GET             (0x08) // 查询当前显示的文件
// OTA               
#define BLE_FILM_TRANS_CH_OTA_LEN                      (0x10)
#define BLE_FILM_TRANS_CH_OTA_DATA                     (0x11)
#define BLE_FILM_TRANS_CH_OTA_START                    (0x12)
#define BLE_FILM_TRANS_CH_OTA_STOP                     (0x13)
// FILM控制               
// 0x20 / 0x21 已废弃：播放模式语义已下移到图片 app 参数通道（0x45），
// 命令号按“命令值一旦定义不再变更”原则保留，收到后忽略/回 0xFF
#define BLE_FILM_TRANS_CH_CTRL_MODE                    (0x20) // [已废弃] Film模式切换
#define BLE_FILM_TRANS_CH_CTRL_MODE_GET                (0x21) // [已废弃] Film模式查询
#define BLE_FILM_TRANS_CH_CTRL_RESET                   (0x22) // 重置设备到出厂
#define BLE_FILM_TRANS_CH_CTRL_PWRREAD                 (0x23) // 获取电量
#define BLE_FILM_TRANS_CH_CTRL_REBOOT                  (0x24) // 重启设备
#define BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF              (0x25) // 休眠模式开关设置
#define BLE_FILM_TRANS_CH_CTRL_SLEEPONOFF_GET          (0x26) // 休眠模式开关查询
#define BLE_FILM_TRANS_CH_CTRL_SLEEPMODE               (0x27) // 休眠模式 定时唤醒开关设置
#define BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_GET           (0x28) // 休眠模式 定时唤醒开关查询
#define BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME          (0x29) // 定时唤醒开关时间设置（单位分钟）
#define BLE_FILM_TRANS_CH_CTRL_SLEEPMODE_TIME_GET      (0x2A) // 定时唤醒开关时间查询（单位分钟）
#define BLE_FILM_TRANS_CH_CTRL_SDRESET                 (0x2B) // SD卡格式化
#define BLE_FILM_TRANS_CH_CTRL_LED_MODE                (0x2C) // LED 模式设置（0=常亮 1=常灭 2=自动）
#define BLE_FILM_TRANS_CH_CTRL_LED_MODE_GET            (0x2D) // LED 模式查询
#define BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_START         (0x2E) // 启动 WiFi 扫描，回 1B 状态（0=开始 1=忙 2=WiFi未启用 3=失败）
#define BLE_FILM_TRANS_CH_CTRL_WIFI_SCAN_RESULT        (0x2F) // 查询扫描结果：状态+B 数量+AP 列表

/* 系统设置 TLV：0x62 设置（app 层应用后回当前快照），0x6F 查询快照。
   TAG 表与经典固件共用，见 docs/blecmd/blecmd_protocol.md §3.10。 */
#define BLE_FILM_TRANS_CH_CTRL_SETTINGS                (0x62)
#define BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET            (0x6F)

#define BLE_SETTINGS_TAG_SLEEP_TIMEOUT                 (0x01) // u16 秒
#define BLE_SETTINGS_TAG_LED_BRIGHTNESS                (0x02) // u8 1~100
#define BLE_SETTINGS_TAG_LED_MODE                      (0x03) // u8 0~2
#define BLE_SETTINGS_TAG_LANGUAGE                      (0x04) // u8 0=中文 1=English
#define BLE_SETTINGS_TAG_BOOT_PAGE                     (0x05) // u8 0=显示 1=跳过
#define BLE_SETTINGS_TAG_START_APP                     (0x06) // u8 app_start_t
#define BLE_SETTINGS_TAG_SCREENSHOT                    (0x07) // u8 0/1
#define BLE_SETTINGS_TAG_NFC                           (0x08) // u8 0/1（NFC 机型）
#define BLE_SETTINGS_TAG_BT                            (0x09) // u8 0/1
#define BLE_SETTINGS_TAG_WIFI                          (0x0A) // u8 0/1
#define BLE_SETTINGS_TAG_SLEEP_MODE                    (0x0B) // u8 0/1
#define BLE_SETTINGS_TAG_AUTO_WAKE                     (0x0C) // u8 0/1
#define BLE_SETTINGS_TAG_WAKE_INTERVAL                 (0x0D) // u16 分钟
#define BLE_SETTINGS_TAG_LED_EFFECT                    (0x0E) // u8 0=呼吸 1=渐变
#define BLE_SETTINGS_TAG_LED_BREATH_COLOR              (0x0F) // u8[3] RGB
#define BLE_SETTINGS_TAG_LED_RAINBOW_COLOR             (0x10) // u8[3] RGB（渐变主色）
// 网络控制
#define BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE             (0x30) // WiFi开关设置
#define BLE_FILM_TRANS_CH_CTRL_WIFI_ENABLE_GET         (0x31) // WiFi开关查询
#define BLE_FILM_TRANS_CH_CTRL_WIFI_SSID               (0x32) // WiFi SSID设置
#define BLE_FILM_TRANS_CH_CTRL_WIFI_SSID_GET           (0x33) // WiFi SSID查询
#define BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD           (0x34) // WiFi 密码设置
#define BLE_FILM_TRANS_CH_CTRL_WIFI_PASSWORD_GET       (0x35) // WiFi 密码查询
#define BLE_FILM_TRANS_CH_CTRL_FILM_API_URL            (0x36) // HTTP下载film文件的API地址设置
#define BLE_FILM_TRANS_CH_CTRL_FILM_API_URL_GET        (0x37) // HTTP下载film文件的API地址查询
#define BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT            (0x38) // 连接WiFi
#define BLE_FILM_TRANS_CH_CTRL_WIFI_DISCONNECT         (0x39) // 断开WiFi连接
#define BLE_FILM_TRANS_CH_CTRL_WIFI_CONNECT_GET        (0x3A) // 查询WiFi连接状态 0：未连接 1：已连接
#define BLE_FILM_TRANS_CH_CTRL_WIFI_CLEAR              (0x3B) // 清除网络配置信息
#define BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD           (0x3C) // 开始下载film文件
#define BLE_FILM_TRANS_CH_CTRL_FILM_DOWNLOAD_STATE     (0x3D) // 查询下载状态

#define BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL      (0x3E) // HTTP心跳地址设置
#define BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_URL_GET  (0x3F) // HTTP心跳地址查询
#define BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL     (0x40) // 心跳间隔设置（1字节，5-180秒）
#define BLE_FILM_TRANS_CH_CTRL_FILM_HEARTBEAT_INTERVAL_GET (0x41) // 心跳间隔查询
#define BLE_FILM_TRANS_CH_CTRL_SCREEN_RESOLUTION_GET       (0x42) // 屏幕分辨率查询（宽2字节+高2字节，大端）

// 注意：0x43 / 0x44 归 dock 底座固件（USB HID 键盘键值设置/查询，见 frame_film_dock 的
// service_cmd.h），冰箱贴固件不使用这两个命令号。app 控制通道排在 app 参数通道之后，
// 使 0x45~0x4C 成为连续的 app 通道区间。
#define BLE_FILM_TRANS_CH_CTRL_APP_SWITCH                  (0x4B) // app_id; optional IMAGE basename + NUL (targeted-open response: app_id,status)
#define BLE_FILM_TRANS_CH_CTRL_APP_CURRENT_GET             (0x4C) // 查询当前 app（返回 1字节 app_id）

// 时间同步：4字节大端 Unix 秒（UTC）+ 2字节大端时区（距 UTC 分钟数，东为正，东八区=+480）。
// 设备应用后**回显同样的 6 字节**，连接端据此确认。
// 注：dock 固件的命令表是独立一份（service_cmd.c），未实现此号。
#define BLE_FILM_TRANS_CH_CTRL_TIME_SYNC                   (0x4D) // 时间 + 时区同步

// 远程按键注入（模拟本机按键，让连接端当遥控器用）：1 字节键值，取值见下方
// BLE_KEY_* 。设备把它当作一次真实按键事件投给 app 层（走与 HAL 输入完全相同的
// 通路，因此菜单导航 / 双击退回 / 长按休眠等语义一并生效），**回显同样 1 字节**。
// 注意：不带"按下/抬起"概念 —— 这里发的每个值都是一个已结算的按键事件，
// 与 HAL 上报的粒度一致（长按/双击都由输入层判定完毕后上报一次）。
// 注：dock 固件没有 app 层（按键是 PC 键盘），未实现此号。
#define BLE_FILM_TRANS_CH_CTRL_KEY_INJECT                  (0x4E) // 远程按键注入

/* 动图按名播放：文件名 UTF-8 + NUL；设备解析 /sdcard/animation 列表后切到动图 app。
   回包 1 字节 status：0 成功 / 1 不存在或不可播放 / 2 不支持 / 3 忙或休眠流程中 / 4 参数错误。
   放在 0x4E 之后顺延，避免占用已分配的 app 参数通道。 */
#define BLE_FILM_TRANS_CH_CTRL_ANIM_PLAY                   (0x4F)

// Ark 临时直传：凭据仅在本次 RAM 会话使用，不改持久化 WiFi 配网。
#define BLE_FILM_TRANS_CH_DIRECT_START                     (0x50)
#define BLE_FILM_TRANS_CH_DIRECT_STATUS                    (0x51)
#define BLE_FILM_TRANS_CH_DIRECT_CANCEL                    (0x52)
#define BLE_FILM_TRANS_CH_PROFILE_READ                     (0x53) // Ark 通行证资料 JSON 分块读取
#define BLE_FILM_TRANS_CH_DEVICE_NAME_GET                  (0x54) // 查询已配置完整名称
#define BLE_FILM_TRANS_CH_DEVICE_NAME_SET                  (0x55) // 设置 UTF-8 后缀 + NUL，下次 BLE 初始化生效
#define BLE_FILM_TRANS_CH_BUILD_INFO_GET (0x56)
#define BLE_FILM_TRANS_CH_DIRECT_OTA_START (0x57)
#define BLE_FILM_TRANS_CH_DIRECT_OTA_APPLY (0x58)
#define BLE_FILM_TRANS_CH_CAPABILITIES_GET (0x59) // Ark version + flags: bit0=color pass, bit1=WiFi file, bit2=catalog, bit3=atomic IMAGE open, bit4=SoftAP, bit5=ABC9 preview, bit6=hardware identity, bit7=NFC wallet, bit8=file paths, bit9=screenshot, bit10=fullscreen pass (mono/color; color also needs bit0), bit11=I006 ABC9 app profile
#define BLE_FILM_TRANS_CH_STORAGE_CATALOG (0x5B) // Ark read-only storage/catalog
/* 按目录 + 文件名管理（Ark，目录号 1=film 2=animation 3=screenshot 4=gb）：
   0x60 删除：dir(1) + 文件名 UTF-8 + NUL → status(1)
   0x61 分块读取：dir(1) + offset(u32 BE) + count(1) + 文件名 UTF-8 + NUL
                → status(1) + offset(u32 BE) + total(u32 BE) + bytes(0..180)
   status：0 成功 / 1 不存在 / 2 IO 错误 / 4 参数错误 */
#define BLE_FILM_TRANS_CH_FILE_PATH_DELETE (0x60)
#define BLE_FILM_TRANS_CH_FILE_PATH_READ (0x61)
#define BLE_FILE_PATH_CHUNK_MAX (180)
#define BLE_FILM_TRANS_CH_DIRECT_FILE_START (0x5A) // SSID\0PASSWORD\0URL\0相对路径\0
#define BLE_FILM_TRANS_CH_DIRECT_AP_PREPARE (0x5C) // 空请求：准备 SoftAP
#define BLE_FILM_TRANS_CH_HARDWARE_INFO_GET (0x5D) // 空请求：查询硬件身份
#define BLE_DIRECT_START_DATA_MAX                         (192)

/* 蓝牙实时日志（仅 Ark）：0x5E 开关/查询（1B：0=关 1=开；空 payload=查询），
   0x5F 设备→连接端日志流（DATA 为原始日志文本，按 BLE 分块可能半行）。
   开关关闭时设备不安装任何日志钩子，行为与之前完全一致。 */
#define BLE_FILM_TRANS_CH_LOG_STREAM_CTRL                 (0x5E)
#define BLE_FILM_TRANS_CH_LOG_STREAM_DATA                 (0x5F)

/* NFC 卡包（仅 n16r8）：建卡 0x63~0x65、管理 0x66、封面 0x67~0x69。
   独立成段，不再与 SoftAP(0x5C)/硬件身份(0x5D) 共用通道、按 payload 长度判别。 */
#define BLE_FILM_TRANS_CH_NFC_CARD_BEGIN                  (0x63)
#define BLE_FILM_TRANS_CH_NFC_CARD_DATA                   (0x64)
#define BLE_FILM_TRANS_CH_NFC_CARD_COMMIT                 (0x65)
#define BLE_FILM_TRANS_CH_NFC_WALLET_CTRL                 (0x66)
#define BLE_FILM_TRANS_CH_NFC_COVER_BEGIN                 (0x67)
#define BLE_FILM_TRANS_CH_NFC_COVER_DATA                  (0x68)
#define BLE_FILM_TRANS_CH_NFC_COVER_COMMIT                (0x69)

#define BLE_FILM_TRANS_CH_VERIFIED_OTA_BEGIN              (0x6A)
#define BLE_FILM_TRANS_CH_VERIFIED_OTA_DATA               (0x6B)
#define BLE_FILM_TRANS_CH_VERIFIED_OTA_FINISH             (0x6C)
#define BLE_FILM_TRANS_CH_VERIFIED_OTA_APPLY              (0x6D)
#define BLE_FILM_TRANS_CH_VERIFIED_OTA_CANCEL             (0x6E)
#define BLE_NFC_CHUNK_MAX                                 (180)

/* 喔Ink（华为 3.98" 无源四色墨水屏，仅 n16r8）：独立通道段，0x70 起。
   主机侧（ForFilm「喔INK」）已完成四色量化、2bpp 打包、LZO 压缩与 7B D3 分包，
   设备只做"收整块 blob → 经 NFC 直发屏幕"，因此这里不解析图像语义。

   0x70 BEGIN ：total(u32 BE) + crc32(u32 BE)            → status(1)
   0x71 DATA  ：offset(u32 BE) + chunk(<=BLE_WOINK_CHUNK_MAX)
                                                        → status(1) + received(u32 BE)
   0x72 COMMIT：空                                       → status(1) 0=已受理 1=忙 4=无会话
   0x73 STATUS：空                                       → state(1) + progress(1) + error(1)
   0x74 ABORT ：空                                       → status(1)
   state：0=检测中 1=已检测到 2=接收中 3=刷屏中 4=完成 5=失败
   注：一张图的刷屏数据通常 40~110KB，偏移必须 32 位（早期 16 位版本在 64KB 处回绕，
   表现为设备持续回 PARAM）。 */
#define BLE_FILM_TRANS_CH_WOINK_BEGIN                     (0x70)
#define BLE_FILM_TRANS_CH_WOINK_DATA                      (0x71)
#define BLE_FILM_TRANS_CH_WOINK_COMMIT                    (0x72)
#define BLE_FILM_TRANS_CH_WOINK_STATUS                    (0x73)
#define BLE_FILM_TRANS_CH_WOINK_ABORT                     (0x74)
/* 单包数据上限受 app 层事件负载（SYS_EVENT_PAYLOAD_MAX=192）限制：4+176 < 191；
   整帧 = 4 + 180 = 184 字节，仍小于卡包通道已验证可用的 186 字节帧。 */
#define BLE_WOINK_CHUNK_MAX                               (176)

/* 游戏手柄输入（仅 Ark，配合模拟器 app）：DATA = 2 字节大端按键位图，1=按下。
   bit0 A / bit1 B / bit2 Select / bit3 Start / bit4 Right / bit5 Left /
   bit6 Up / bit7 Down / bit8 R / bit9 L / bit10 EXIT（停模拟器回列表）。
   设备不回包（高频实时输入，允许丢包）。
   消费方是 film_app 的 GB 模拟器，由 CONFIG_INK_HAS_GB 控制、两变体都编，
   app 自己的任务轮询 service_gamepad_get()；ForFilm「设置 → 蓝牙遥控 → 游戏手柄」发送。 */
#define BLE_FILM_TRANS_CH_GAMEPAD_INPUT                   (0x75)

/* 蓝牙设备名 = 编译期前缀 SYS_DEVICE_NAME "-"（ink 为 "FRAMEFILM-" 10B，与经典冰箱贴
   一致；ark 为 "FRAMEFILMARK-" 13B）+ 可配置后缀（1..19B），完整名上限 29B
   （不含结尾 NUL，缓冲 30B）。后缀持久化在 ServiceBle_Def_t.ble_name（service_param.h）。 */
#define BLE_DEVICE_NAME_MAX_BYTES                         (29)

/* KEY_INJECT 的键值。与 input_press_type_t 无关：协议层不依赖 HAL 枚举，
 * 映射在 app 层完成（见 app_manager 的按键注入分支）。
 * 覆盖本机全部按键语义：上下选择 / 确认单击 / 确认双击（退回）/ 确认长按（休眠）。 */
#define BLE_KEY_SHORT                                      (0x00) // 确认键单击
#define BLE_KEY_LONG                                       (0x01) // 确认键长按（= 手动休眠）
#define BLE_KEY_UP                                         (0x02) // 上
#define BLE_KEY_DOWN                                       (0x03) // 下
#define BLE_KEY_DOUBLE                                     (0x04) // 确认键双击（= 退回主菜单）
#define BLE_KEY_BACK                                       (0x05) // 显式返回（n16r8 的 BACK）
#define BLE_KEY_MAX                                        (BLE_KEY_BACK)

// app 参数通道（0x45~0x4A）：payload 为 TLV 列表，BLE 层不解析语义，只整包上浮给 app 层
// 约定：设置通道 = param_ch，查询通道 = param_ch + 1
#define BLE_FILM_TRANS_CH_APP_IMAGE_PARAM                  (0x45) // 图片 app 参数设置
#define BLE_FILM_TRANS_CH_APP_IMAGE_PARAM_GET              (0x46) // 图片 app 参数查询
#define BLE_FILM_TRANS_CH_APP_TEMPLATE_PARAM               (0x47) // 模板 app 参数设置
#define BLE_FILM_TRANS_CH_APP_TEMPLATE_PARAM_GET           (0x48) // 模板 app 参数查询
#define BLE_FILM_TRANS_CH_APP_ANIM_PARAM                   (0x49) // 动图 app 参数设置
#define BLE_FILM_TRANS_CH_APP_ANIM_PARAM_GET               (0x4A) // 动图 app 参数查询

#define BLE_APP_PARAM_CH_FIRST                             (BLE_FILM_TRANS_CH_APP_IMAGE_PARAM)
#define BLE_APP_PARAM_CH_LAST                              (BLE_FILM_TRANS_CH_APP_ANIM_PARAM_GET)

/*********************************************************************
* TYPEDEFS
*/

/**
 * @brief 当前 app 查询回调（由 app 层注册）
 *
 * @return 当前 app_id（未注册时返回 0xFF）
 */
typedef uint8_t (*service_ble_app_id_get_cb_t)(void);

typedef struct
{
    uint8_t ID;
    uint8_t subID;
    uint8_t len;
    uint8_t *pdata;
} ble_msg_t;

// 数据包构成 1byte 头 1byte 通道 1byte 数据长度 nbyte 数据(数据长度) 1byte 校验和(和校验)
typedef struct
{
    uint8_t ch;          //通道
    uint8_t len;         //数据长度
    uint8_t sum;         //校验和
    uint8_t *pdata;
} ble_cmd_t;

/*********************************************************************
 * CONSTANTS
 */


/*********************************************************************
 * LOCAL VARIABLES
 */


/*********************************************************************
 * GLOBAL VARIABLES
 */


/*********************************************************************
 * LOCAL FUNCTIONS
 */


/*********************************************************************
 * GLOBAL FUNCTIONS
 */
extern void service_ble_init(void);

/**
 * @brief 蓝牙开关：运行期起停协议栈（参考 WiFi 的开关语义）
 *
 * 关：停广播并注销服务；开：重新注册并恢复广播（从未拉起过则整栈初始化）。
 * 与 service_ble_init() 一致：**不开启就不初始化**。
 * 内部会写 g_service_param.ble.ble_enable，但**不落盘**，调用方自行 service_param_save()。
 */
extern void service_ble_apply_enable(uint8_t on);
extern void service_ble_msg_send(void *p_msg, bool in_isr);
extern void service_ble_msg_gatts_cmd_send( uint8_t const *p_data, uint16_t len );
extern void service_ble_transfer_disconnected(void); // GATT 回调中仅标记，不阻塞
/* 入睡屏障：拒收新命令，等待 BLE 任务取消并关闭其文件写入。 */
extern bool service_ble_prepare_sleep(void);
/* Transfer-only stack shutdown. Does not change the saved BLE setting. */
extern bool service_ble_wifi_pause(void);
extern bool service_ble_wifi_resume(void);
extern bool service_ble_wifi_paused(void);
extern void service_ble_msg_gatts_data_send( uint8_t const *p_data, uint16_t len, uint8_t ch);

/**
 * @brief 按 BLE 帧格式回发一包数据（内部拼 0x55 / CH / LEN / 校验和）
 *
 * @param ch   通道号
 * @param data 数据负载，可为 NULL
 * @param len  数据长度，超过上限自动截断
 */
extern void service_ble_send_resp(uint8_t ch, const uint8_t *data, uint8_t len);

/**
 * @brief 注册当前 app 查询回调
 *
 * 供 APP_CURRENT_GET 命令回包使用。
 *
 * @param cb 回调函数指针（NULL 取消注册）
 */
extern void service_ble_set_app_id_get_cb(service_ble_app_id_get_cb_t cb);

/**
 * @brief 加载/刷新当前蓝牙设备名（0x54/0x55 与广播名共用）
 *
 * 读 g_service_param.ble.ble_name 里的后缀；未配置或存值非法时用蓝牙 MAC 派生并写回内存参数。
 * 由 gatts 在蓝牙初始化/重初始化时调用：GATT Device Name(0x2A00) 与广播数据都在那时才建立，
 * 所以 0x55 改名后要重启设备或关开蓝牙才会反映到广播名上。
 */
extern void service_ble_device_name_init(void);

/** @brief 取当前完整设备名（指向静态缓冲，调用方不得释放或修改） */
extern const char *service_ble_device_name_get(void);

/**
 * @brief 设置设备名后缀（UTF-8 + NUL，1..16 字节），校验通过后写参数并落盘
 *
 * @return 0 = 已保存，1 = 参数非法（当前名称与已存参数均不变）
 */
extern uint8_t service_ble_device_name_set(const uint8_t *suffix, size_t payload_len);


#ifdef __cplusplus
extern "C"}
#endif

#endif /* __SERVICE_BLE_H__ */
