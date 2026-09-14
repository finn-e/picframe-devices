#ifndef CONFIG_STORE_H
#define CONFIG_STORE_H

#include <stdbool.h>
#include <stddef.h>

#define APP_MAX_SSID_LEN  64
#define APP_MAX_PASS_LEN  64
#define MAX_URL_LEN       128
#define MAX_USER_LEN      64
#define MAX_TOKEN_LEN     128
#define MAX_ORIENT_LEN    32
#define MAX_ZIP_VER_LEN   64

typedef struct {
    char ssid[APP_MAX_SSID_LEN];
    char password[APP_MAX_PASS_LEN];
    char server_url[MAX_URL_LEN];
    char username[MAX_USER_LEN];
    char token[MAX_TOKEN_LEN];
    bool landscape_flipped;
    bool portrait_flipped;
} app_wifi_config_t;

typedef struct {
    char orientation[MAX_ORIENT_LEN];
    int sleep_interval;
    int image_index;
    char daily_zip_version[MAX_ZIP_VER_LEN];
    // We can parse or update the JSON directly when calling API configs
} sd_config_t;

// Board-specific data-storage backend hook. Mounts whatever holds the
// "data" partition (playlist/orientation config + downloaded image .bin
// files) and writes its VFS mount point into base_path_out (e.g. "/sd" or
// "/spiffs"). config_store.c provides a weak default implementation that
// mounts an SD card via SDMMC (PhotoPainter's original behavior, pins
// hardcoded there); boards with no SD card (e.g. XIAO-EE04, flash-only)
// should provide a strong override elsewhere in their own firmware that
// mounts/re-uses an internal-flash filesystem instead. This keeps
// config_store's file-based API (config_load_sd/config_save_sd) unchanged
// across storage backends.
bool board_mount_data_storage(char *base_path_out, size_t base_path_len);

bool config_init_fs(void); // Mount SPIFFS and data storage (SD card or board override)
bool config_load_wifi(app_wifi_config_t *cfg);
bool config_save_wifi(const app_wifi_config_t *cfg);
bool config_load_sd(sd_config_t *cfg);
bool config_save_sd(const sd_config_t *cfg);

#endif // CONFIG_STORE_H
