#ifndef HOST_HAL_NFC_H
#define HOST_HAL_NFC_H

typedef int esp_err_t;
enum { ESP_OK, ESP_ERR_INVALID_STATE, ESP_ERR_NOT_FINISHED };
esp_err_t hal_nfc_sleep_arm(void);
void hal_nfc_deinit(void);

#endif
