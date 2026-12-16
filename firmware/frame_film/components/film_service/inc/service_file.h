#ifndef __SERVICE_FILE_H__
#define __SERVICE_FILE_H__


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
#define FILM_FILE_EXT               ".film"

#define FILE_LOAD_STATE_NONE        (0)
#define FILE_LOAD_STATE_LOADING     (1)
#define FILE_LOAD_STATE_DONE        (2)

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
    MSG_FILE_SAVE_START,      // 开始保存文件
    MSG_FILE_SAVE_DATA,       // 保存文件数据
    MSG_FILE_SAVE_STOP,       // 停止保存文件
} file_msg_type_t;

typedef struct {
    file_msg_type_t ID;
    uint32_t file_id;
    uint32_t file_size;
    uint32_t data_len;
    uint8_t *pdata;
    uint8_t compressed;  // 1=本次 DATA 是 zlib(deflate) 压缩流，STOP 时需 inflate 还原
} file_msg_t;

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

/**
 * @brief 刷新文件列表
 *
 * 此函数用于刷新文件列表，扫描SD卡中的.film文件。
 */
extern void service_file_refresh_list(void);

/**
 * @brief 保存文件数据
 *
 * 此函数用于通过BLE接收文件数据并保存到SD卡。
 *
 * @param pfilename 文件名
 * @param file_size 文件大小
 * @param pdata 数据指针
 * @param data_len 数据长度
 * @return int 0:成功, -1:失败
 */
extern int service_file_save_data(const char *pfilename, uint32_t file_size, uint8_t *pdata, uint32_t data_len);

/**
 * @brief 开始保存文件
 *
 * 此函数用于开始BLE文件传输，初始化文件保存。
 *
 * @param pfilename 文件名（不含扩展名，落盘自动补 .film）
 * @param file_size 传输字节数（压缩时为压缩后长度）
 * @param compressed 1=DATA 为 zlib 压缩流，STOP 时 inflate 还原；0=原始 film
 * @return int 0:成功, -1:失败
 */
extern int service_file_save_start(const char *pfilename, uint32_t file_size, uint8_t compressed);

/**
 * @brief 停止保存文件
 *
 * 此函数用于完成BLE文件传输，关闭文件句柄。
 */
extern void service_file_save_stop(uint8_t auto_load);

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
 * @brief 删除文件
 *
 * 此函数用于删除指定ID的文件。
 *
 * @param file_id 文件ID
 * @return int 0:成功, -1:失败
 */
extern int service_file_delete(uint32_t file_id);


#ifdef __cplusplus
}
#endif

#endif /* __SERVICE_FILE_H__ */
