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

/* 能力位：bit17 = 支持 zlib 压缩 film 传输（0x59 caps flags，大端） */
#define BLE_CAPS_FLAG_ZLIB_FILM        (1u << 17)
/* FILE_LEN(0x01) 扩展：len=5 且第5字节=0x5A 表示后续 DATA 为 zlib deflate 流 */
#define FILM_COMPRESSED_FLAG           (0x5A)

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
#define BLE_FILM_TRANS_CH_CTRL_MODE                    (0x20) // Film模式切换 （0：手动，1：自动）
#define BLE_FILM_TRANS_CH_CTRL_MODE_GET                (0x21) // Film模式查询 （0：手动，1：自动）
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

/* 系统设置 TLV：0x62 设置（设备回当前快照），0x6F 查询快照。
   与 Ark 共用同一套 TAG；经典固件只实现自己有的项，未知 TAG 忽略。
   TAG 值定义见 docs/blecmd/blecmd_protocol.md §3.10。 */
#define BLE_FILM_TRANS_CH_CTRL_SETTINGS                (0x62)
#define BLE_FILM_TRANS_CH_CTRL_SETTINGS_GET            (0x6F)

#define BLE_SETTINGS_TAG_SLEEP_TIMEOUT                 (0x01) // u16 秒
#define BLE_SETTINGS_TAG_LED_BRIGHTNESS                (0x02) // u8 1~100
#define BLE_SETTINGS_TAG_LED_MODE                      (0x03) // u8 0~2
#define BLE_SETTINGS_TAG_LANGUAGE                      (0x04) // u8 0=中文 1=English（Ark）
#define BLE_SETTINGS_TAG_BOOT_PAGE                     (0x05) // u8 0=显示 1=跳过（Ark）
#define BLE_SETTINGS_TAG_START_APP                     (0x06) // u8 app_start_t（Ark）
#define BLE_SETTINGS_TAG_SCREENSHOT                    (0x07) // u8 0/1（Ark）
#define BLE_SETTINGS_TAG_NFC                           (0x08) // u8 0/1（Ark NFC 机型）
#define BLE_SETTINGS_TAG_BT                            (0x09) // u8 0/1（Ark）
#define BLE_SETTINGS_TAG_WIFI                          (0x0A) // u8 0/1
#define BLE_SETTINGS_TAG_SLEEP_MODE                    (0x0B) // u8 0/1
#define BLE_SETTINGS_TAG_AUTO_WAKE                     (0x0C) // u8 0/1
#define BLE_SETTINGS_TAG_WAKE_INTERVAL                 (0x0D) // u16 分钟
#define BLE_SETTINGS_TAG_LED_EFFECT                    (0x0E) // u8 0=呼吸 1=渐变
#define BLE_SETTINGS_TAG_LED_BREATH_COLOR              (0x0F) // u8[3] RGB
#define BLE_SETTINGS_TAG_LED_RAINBOW_COLOR             (0x10) // u8[3] RGB（渐变主色）
#define BLE_SETTINGS_TAG_ROTATE_180                    (0x11) // u8 0/1（Still 屏幕旋转180°）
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

/* 设备名：0x54 查询完整名，0x55 设置后缀（UTF-8 + NUL，1..16 字节）。
   完整名 = 机型前缀 + "-" + 后缀（未配置后缀时用蓝牙 MAC 派生）。
   改名在下次蓝牙初始化/重启后反映到广播名。 */
#define BLE_FILM_TRANS_CH_DEVICE_NAME_GET                  (0x54)
#define BLE_FILM_TRANS_CH_DEVICE_NAME_SET                  (0x55)

/* 构建信息：空请求，回 状态(1) + OTA 槽上限(4, 大端) + app ELF SHA256(32) +
   版本字符串 + NUL + 工程名 + NUL。与 Ark 的 0x56 报文格式一致。 */
#define BLE_FILM_TRANS_CH_BUILD_INFO_GET                   (0x56)

/* 能力协商：空请求，回 version(1) + flags(4，大端)。
   flags 位定义与 Ark 保持一致，便于客户端统一解析：
     bit0=8bpp 彩色  bit1=WiFi 文件传输  bit2=目录清单  bit3=原子打开
     bit4=SoftAP      bit5=ABC9           bit6=硬件识别    bit7=NFC
     bit8=按路径管理  bit9=截图          bit10=全屏通行证 bit12=校验 OTA */
#define BLE_FILM_TRANS_CH_CAPABILITIES_GET                 (0x59)

/* 硬件识别：空请求，回 状态(1) + chip_id(2) + chip_revision(2) +
   flash(4) + psram(4) + psram_bus(1) + target_id(ASCII, 无 NUL) */
#define BLE_FILM_TRANS_CH_HARDWARE_INFO_GET                (0x5D)

/* 蓝牙实时日志：0x5E 开关/查询（1B：0=关 1=开；空 payload=查询），
   0x5F 设备→连接端日志流（DATA 为原始日志文本，按 BLE 分块可能半行）。 */
#define BLE_FILM_TRANS_CH_LOG_STREAM_CTRL                  (0x5E)
#define BLE_FILM_TRANS_CH_LOG_STREAM_DATA                  (0x5F)

/* 蓝牙名 = 编译期机型前缀 + "-" + 可配置后缀，完整名上限 29B（不含 NUL，缓冲 30B） */
#define BLE_DEVICE_NAME_MAX_BYTES                          (29)

/*********************************************************************
* TYPEDEFS
*/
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
extern void service_ble_msg_send(void *p_msg, bool in_isr);
extern void service_ble_msg_gatts_cmd_send( uint8_t const *p_data, uint16_t len );
extern void service_ble_msg_gatts_data_send( uint8_t const *p_data, uint16_t len, uint8_t ch);

/**
 * @brief 按 BLE 帧格式回发一包数据（内部拼 0x55 / CH / LEN / 校验和）
 *
 * @param ch   通道号
 * @param data 数据负载，可为 NULL
 * @param len  数据长度（<= 192）
 */
extern void service_ble_send_resp(uint8_t ch, const uint8_t *data, uint8_t len);

/**
 * @brief 加载/刷新当前蓝牙设备名（0x54/0x55 与广播名共用）
 *
 * 读附加参数里的后缀；未配置或存值非法时用蓝牙 MAC 派生并写回内存。
 * 由 gatts 在蓝牙初始化/重初始化时调用。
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
