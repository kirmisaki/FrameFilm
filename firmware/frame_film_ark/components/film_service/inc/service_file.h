#ifndef __SERVICE_FILE_H__
#define __SERVICE_FILE_H__

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "service_codec.h"



/*********************************************************************
 * INCLUDES
 */


/*********************************************************************
 * CPPMIX
 */
#ifdef __cplusplus
extern "C" {
#endif

/*********************************************************************
 * MACROS
 */
#define FILE_TAG                    "file"
#define FILM_DIR                    "/sdcard/film"
#define ANIM_DIR                    "/sdcard/animation"
#define SCREENSHOT_DIR              "/sdcard/screenshot"
#define GB_DIR                      "/sdcard/gb"
#define FILM_FILE_EXT               ".film"

#define FILE_LOAD_STATE_NONE        (0)
#define FILE_LOAD_STATE_LOADING     (1)
#define FILE_LOAD_STATE_DONE        (2)
#define FILE_LOAD_STATE_FAILED      (3)   // 加载失败（过大/读失败）：与 NONE(未请求) 区分，调用方据此停止重试

/* 单文件"整份读进 PSRAM"的尺寸上限（file_load_event 一次性 malloc 整文件）。
   超过它必然分配失败，并记录为 FILE_LOAD_STATE_FAILED；上层（service_film）
   据此改走"按帧从 SD 读"的流式路径，所以大文件仍能播放，只是每帧多一次读卡。
   实测运行时最大连续 PSRAM 块约 1.75MB，这里留出余量。 */
#define SERVICE_FILE_PSRAM_MAX_BYTES    (1536 * 1024)

/* 无文件时用这个值表示"没有失败记录" */
#define FILE_ID_NONE                (0xFFFFFFFFu)

/*********************************************************************
* TYPEDEFS
*/
typedef struct {
    char filename[256];  // 文件名
    uint32_t file_size;  // 文件大小
} file_item_t;

typedef enum {
    MSG_FILE_LIST_REFRESH,    // 刷新文件列表
    MSG_FILE_LOAD,            // 加载文件
    MSG_FILE_LOAD_NEXT,       // 加载下一个文件
    MSG_SD_MOUNTED,           // SD卡挂载
    MSG_SD_UNMOUNTED,         // SD卡卸载
    MSG_FILE_SAVE_START,      // 开始保存文件（当前工作目录 + 文件名）
    MSG_FILE_SAVE_START_TO,   // 开始保存文件（显式相对路径，不参与列表/事件）
    MSG_FILE_SAVE_DATA,       // 保存文件数据
    MSG_FILE_SAVE_STOP,       // 停止保存文件
    MSG_FILE_SAVE_ABORT,      // 撤销当前上传
} file_msg_type_t;

typedef struct {
    file_msg_type_t ID;
    uint32_t file_id;
    uint32_t file_size;
    uint32_t data_len;
    uint8_t *pdata;
    uint8_t owner;
    uint8_t encoding;         // file_wire_encoding_t：FILE_DATA 是原始字节还是 zlib 流
    void (*done)(void *context, int result, int64_t write_us);
    void *context;
} file_msg_t;

typedef enum {
    FILE_SAVE_BLE = 1,
    FILE_SAVE_WIFI = 2,
} file_save_owner_t;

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
/**
 * @brief 初始化文件服务
 *
 * 此函数用于初始化文件服务，创建任务和消息队列，
 * 初始化状态变量，检查SD卡状态。
 */
extern void service_file_init(void);

/** Independent read-only scan: directory 1=film, 2=animation, 3=screenshot (regular .film >=32B),
 *  4=gb (/sdcard/gb 下的 .gb/.gbc 游戏文件，仅常规非空文件). */
extern int service_file_catalog(uint8_t directory, uint32_t index, uint32_t *count, char *name, size_t name_size);

/**
 * @brief 设置当前文件目录
 *
 * 切换目录（如 /sdcard/film 或 /sdcard/animation）后清空文件列表并触发刷新。
 * 用于图片/动图不同目录的复用。
 *
 * @param dir 目标目录字符串（必须以 '\0' 结尾）
 */
extern void service_file_set_dir(const char *dir);

/**
 * @brief 查询当前目录的文件列表是否已刷新完成
 *
 * service_file_set_dir() 为异步刷新，切换目录后需等待列表就绪再读取数量/内容。
 *
 * @return 1 已就绪，0 刷新中
 */
extern uint8_t service_file_is_list_ready(void);

/**
 * @brief 设置目录并同步等待列表就绪
 *
 * 供 app 层切换数据源时使用：内部调用 service_file_set_dir() 后轮询等待
 * 列表刷新完成（超时上限 FILE_DIR_READY_TIMEOUT_MS），返回刷新后的文件数量。
 * 目录未变化时不触发刷新，直接返回当前数量。
 *
 * @param dir 目标目录（NULL 时按当前目录处理）
 * @return uint32_t 列表就绪后的文件数量
 */
extern uint32_t service_file_set_dir_sync(const char *dir);

/**
 * @brief 获取当前文件目录
 *
 * @return const char* 当前目录字符串指针（内部缓冲，只读）
 */
extern const char *service_file_get_dir(void);

/**
 * @brief 刷新文件列表
 *
 * 此函数用于刷新文件列表，扫描SD卡中的.film文件。
 */
extern void service_file_refresh_list(void);

/**
 * @brief 保存文件数据
 *
 * 同步写入当前 owner 的暂存文件。调用后总是接管并释放 pdata，失败也一样。
 *
 * @param owner 上传来源，BLE/WiFi 会话互斥
 * @param pdata 数据指针
 * @param data_len 数据长度
 * @return int 0:成功, -1:失败
 */
extern int service_file_save_data(file_save_owner_t owner, uint8_t *pdata, uint32_t data_len);
/* Borrow pdata until done(context, result, write_us) on file_task. Never frees pdata.
 * 0: queued, exactly one callback; -1: not queued, no callback.
 * Callback must not block or call synchronous file-service APIs. */
extern int service_file_save_data_async(file_save_owner_t owner, uint8_t *pdata,
                                       uint32_t data_len,
                                       void (*done)(void *, int, int64_t), void *context);


/**
 * @brief 开始保存文件
 *
 * 同步开始上传；已有其他 owner 会话时返回失败，不覆盖其数据。
 *
 * @param pfilename 文件名
 * @param file_size 文件大小
 * @return int 0:成功, -1:失败
 */
extern int service_file_save_start(file_save_owner_t owner, const char *pfilename, uint32_t file_size);

/**
 * @brief 开始保存文件（可指定传输编码）
 *
 * file_size 是线上字节数：RAW 时为文件大小，ZLIB 时为压缩流大小。
 * ZLIB 会话在 FILE_STOP 时先流式 inflate 还原，再走原有校验与原子提交。
 */
extern int service_file_save_start_ex(file_save_owner_t owner, const char *pfilename,
                                      uint32_t file_size, file_wire_encoding_t encoding);

/** 校验相对 /sdcard 的显式目标路径。 */
extern bool service_file_save_path_valid(const char *rel_path);

/**
 * @brief 开始保存文件到显式相对路径
 *
 * 与 service_file_save_start() 的区别：路径相对 /sdcard 指定（如
 * "app/image/cover.film"），保存过程中自动逐级创建父目录，保存完成后
 * 不参与图片/动图列表刷新、不做 relocate、不上浮 SYS_EVT_FILE_SAVED。
 * 用于写入 app 封面等与文件列表无关的资源。
 *
 * @param rel_path  相对 /sdcard 的路径，不允许以 '/' 开头或包含 ".."
 * @param file_size 文件大小
 * @return int 0:成功, -1:失败
 */
extern int service_file_save_start_to(file_save_owner_t owner, const char *rel_path, uint32_t file_size);

/** 显式路径保存，可指定传输编码（语义同 service_file_save_start_ex）。 */
extern int service_file_save_start_to_ex(file_save_owner_t owner, const char *rel_path,
                                         uint32_t file_size, file_wire_encoding_t encoding);

/**
 * @brief 完成保存并提交正式文件
 *
 * 同步检查长度、写入和 close 结果；失败撤销暂存并保留旧文件。
 */
extern int service_file_save_stop(file_save_owner_t owner, uint8_t auto_load);
/** 撤销本 owner 的上传会话；不会撤销其他来源。 */
extern int service_file_save_abort(file_save_owner_t owner);

/**
 * @brief 加载指定文件
 *
 * 此函数用于加载指定ID的文件到PSRAM。
 *
 * @param file_id 文件ID
 * @return int 0:成功, -1:失败
 */
extern int service_file_load(uint32_t file_id);

/**
 * @brief 加载下一个文件
 *
 * 此函数用于加载文件列表中的下一个文件，实现循环加载。
 */
extern void service_file_load_next(void);

/**
 * @brief 获取文件数量
 *
 * 此函数用于获取文件列表中的文件数量。
 *
 * @return uint32_t 文件数量
 */
extern uint32_t service_file_get_count(void);

/**
 * @brief 安全获取文件名
 *
 * 此函数在锁内校验文件列表有效性后，将指定ID的文件名拷贝到调用方缓冲区，
 * 避免跨任务并发刷新文件列表时返回悬空指针。
 *
 * @param file_id  文件ID
 * @param out      输出缓冲区
 * @param out_size 输出缓冲区大小
 * @return int 0:成功, -1:失败（文件ID无效或列表刷新中）
 */
extern int service_file_get_filename_safe(uint32_t file_id, char *out, uint32_t out_size);

/* Resolve an exact basename in the current ready playback list under its lock. */
extern int service_file_find_id(const char *filename, uint32_t *out_id);
/* Read-only preflight with the same suffix/minimum-size rules as the list. */
extern bool service_file_has_film(const char *dir, const char *filename);

/**
 * @brief 取走"最近一次带显示意图且落在图库的保存文件名"（一次性）
 *
 * 上传只刷新文件列表，不会更新图片 app 持久化的当前下标；图片 app 不在当前时，
 * 下次进入会按旧下标显示旧图。进入图片 app 前用它定位刚保存的那张。
 *
 * @param out      输出文件名缓冲；传 NULL 表示只清除标记
 * @param out_size 缓冲大小
 * @return true 有标记（out 有效时已写入文件名）；false 无标记
 */
extern bool service_file_take_last_saved_film(char *out, uint32_t out_size);

/**
 * @brief 获取PSRAM缓冲区指针
 *
 * 此函数用于获取加载文件的PSRAM缓冲区指针。
 *
 * @return uint8_t* PSRAM缓冲区指针
 */
extern uint8_t* service_file_get_buffer(void);

/**
 * @brief 获取缓冲区大小
 *
 * 此函数用于获取PSRAM缓冲区的大小。
 *
 * @return uint32_t 缓冲区大小
 */
extern uint32_t service_file_get_buffer_size(void);

/**
 * @brief 获取当前加载的文件ID
 *
 * 此函数用于获取当前加载的文件ID。
 *
 * @return uint32_t 当前文件ID
 */
extern uint32_t service_file_get_current_id(void);

/**
 * @brief 获取文件加载状态
 *
 * 此函数用于获取当前文件加载状态。
 *
 * @return uint8_t 文件加载状态
 */
extern uint8_t service_file_get_load_complete(void);

/**
 * @brief 获取文件大小
 *
 * 此函数用于获取指定ID的文件大小。
 *
 * @param file_id 文件ID
 * @return uint32_t 文件大小
 */
extern uint32_t service_file_get_size(uint32_t file_id);

/**
 * @brief 指定文件是否已判定"加载失败"
 *
 * 加载失败后（文件过大、读失败）不重复发起加载：否则每次调用都会空等加载超时，
 * 表现为界面卡住、按键无响应。任何一次新的加载请求都会清掉失败记录。
 *
 * @param file_id 文件ID
 * @return int 1:该文件已判定失败, 0:否
 */
extern int service_file_is_load_failed(uint32_t file_id);

/**
 * @brief 删除文件
 *
 * 此函数用于删除指定ID的文件。
 *
 * @param file_id 文件ID
 * @return int 0:成功, -1:失败
 */
extern int service_file_delete(uint32_t file_id);

/**
 * @brief 目录号 → SD 卡目录路径
 *
 * @param directory 1=/sdcard/film 2=/sdcard/animation 3=/sdcard/screenshot
 * @return 目录常量；非法目录号返回 NULL
 */
extern const char *service_file_dir_path(uint8_t directory);

/**
 * @brief 校验"单级文件名"是否安全可用
 *
 * 拒绝空名、路径分隔符、"." / ".." 以及超长名字，供按名删除/读取命令使用。
 */
extern bool service_file_name_valid(const char *name);

/**
 * @brief 按文件名删除指定目录下的文件
 *
 * 与 service_file_delete()（按当前列表下标）不同：本接口不依赖当前工作目录，
 * 用于网页管理 /sdcard/animation 与 /sdcard/screenshot。
 * 若删除的正是当前工作目录，会作废已加载缓冲并异步刷新列表。
 *
 * @return 0 成功；1 文件不存在；2 参数/IO 错误
 */
extern int service_file_delete_in_dir(uint8_t directory, const char *name);


#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_FILE_H__ */
