// Board-specific data-storage backend for XIAO-EE04-7in3 (Seeed EE04 board,
// XIAO ESP32-S3-Plus). This board has no SD card — everything (wifi config,
// playlist/orientation config, and downloaded image .bin files) lives on
// internal flash under the SPIFFS "storage" partition, matching the
// MicroPython firmware's flash-only /images/ layout.
//
// config_store.c's config_init_fs() mounts SPIFFS at /spiffs itself before
// calling board_mount_data_storage(); this strong definition overrides the
// weak SD-card default in config_store.c (which is PhotoPainter's SDMMC
// backend) and simply reuses that same already-mounted SPIFFS partition as
// the "data" storage backend, so config_load_sd/config_save_sd and all
// downloaded-image paths resolve under /spiffs instead of /sd.
#include "config_store.h"
#include <string.h>

bool board_mount_data_storage(char *base_path_out, size_t base_path_len) {
    strncpy(base_path_out, "/spiffs", base_path_len - 1);
    base_path_out[base_path_len - 1] = '\0';
    return true;
}
