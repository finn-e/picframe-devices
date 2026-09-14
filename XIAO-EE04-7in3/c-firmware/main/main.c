#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_ota_ops.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "nvs_flash.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "battery.h"
#include "config_store.h"
#include "wifi_manager.h"
#include "api_client.h"
#include "epd_7in3f.h"
#include "display_overlay.h"
#include "unzip.h"
#include "cJSON.h"

static const char *TAG = "Main";

// Buttons — Seeed EE04 board.
//   KEY1 = GPIO2 → forced full server check-in. Wakes via ext0 (active low).
//   KEY2 = GPIO3 → cycle orientation. Wakes via ext1 (active low).
//   KEY3 = GPIO5 → skip to next image. No deep-sleep wake source (see
//     go_to_sleep) — only usable while already awake, mirroring
//     XIAO-EE04-7in3/main.py's go_to_sleep() comment.
#define KEY1_PIN  2
#define KEY2_PIN  3
#define KEY3_PIN  5

#define FIRMWARE_VERSION  "1.0.0-c"
#define HW_PROFILE        "Seeed-EE04-Spectra6-7in3"

static app_wifi_config_t wifi_cfg;
static sd_config_t sd_cfg;
static bool wifi_ok = false;
static char mac_str[32] = {0};
static char fail_reason[128] = {0};

static bool check_button(gpio_num_t pin) {
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << pin),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io_conf);
    vTaskDelay(pdMS_TO_TICKS(50));
    return gpio_get_level(pin) == 0;
}

static int get_battery_pct(void) {
    // Mirrors get_bat_pct() in XIAO-EE04-7in3/main.py: if the ADC reads low
    // but we appear to be on a stable supply we don't second-guess it here
    // (this board has no USB-presence pin — battery_is_usb_connected()
    // always returns false, see battery.c), so we just clamp unknown (-1)
    // the same way display_overlay already treats negative battery.
    return battery_get_percentage();
}

// OTA Update handler
static bool perform_ota_update(const char *url) {
    ESP_LOGI(TAG, "Starting OTA update from: %s", url);
    esp_http_client_config_t config = {
        .url = url,
        .transport_type = HTTP_TRANSPORT_OVER_SSL,
        .skip_cert_common_name_check = true,
        .timeout_ms = 30000,
        .keep_alive_enable = true,
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &config,
    };

    esp_err_t ret = esp_https_ota(&ota_config);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "OTA Update Succeeded, rebooting...");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_restart();
        return true;
    } else {
        ESP_LOGE(TAG, "OTA Update Failed (%s)", esp_err_to_name(ret));
        return false;
    }
}

static void go_to_sleep(int seconds) {
    if (sd_cfg.sleep_interval <= 0) sd_cfg.sleep_interval = 900;

    ESP_LOGI(TAG, "Preparing for sleep of %d seconds", seconds);
    api_client_cleanup();
    wifi_stop();

    // No PMIC on this board — battery_is_usb_connected() always returns
    // false (see battery.c / battery.py docstring), so unlike PhotoPainter
    // we never take the "simulate sleep via delay" branch here; this board
    // always performs a true deep sleep.
    if (battery_is_usb_connected()) {
        ESP_LOGI(TAG, "USB connected — simulating sleep via delay");
        vTaskDelay(pdMS_TO_TICKS(seconds * 1000));
        esp_restart();
        return;
    }

    epd_power_off();

    // Wake sources (mirrors main.py go_to_sleep()):
    //   KEY1 (GPIO2, active low) -> ext0 wakeup, any press.
    //   KEY2 (GPIO3, active low) -> ext1 wakeup, any-low.
    //   KEY3 (GPIO5) is intentionally NOT a wake source (see header comment).
    esp_sleep_enable_ext0_wakeup(KEY1_PIN, 0);
    esp_sleep_enable_ext1_wakeup(1ULL << KEY2_PIN, ESP_EXT1_WAKEUP_ANY_LOW);

    esp_sleep_enable_timer_wakeup((uint64_t)seconds * 1000000ULL);
    ESP_LOGI(TAG, "Entering deep sleep now");
    esp_deep_sleep_start();
}

static void draw_message_screen(const char **lines, int count, const char *orientation) {
    uint8_t *buf = malloc(EPD_BUF_SIZE);
    if (!buf) return;

    char logo_path[64];
    snprintf(logo_path, sizeof(logo_path), "/spiffs/picframes_logo_%c.bin", (strstr(orientation, "landscape") != NULL) ? 'l' : 'p');
    FILE *lf = fopen(logo_path, "rb");
    if (lf) {
        fread(buf, 1, EPD_BUF_SIZE, lf);
        fclose(lf);
    } else {
        memset(buf, 0x11, EPD_BUF_SIZE); // White fallback
    }

    int battery_pct = get_battery_pct();
    display_overlay_message(buf, lines, count, battery_pct);
    display_overlay_battery_square(buf, battery_pct);

    const char *out_path = "/spiffs/msg_screen.bin";
    FILE *f = fopen(out_path, "wb");
    if (f) {
        fwrite(buf, 1, EPD_BUF_SIZE, f);
        fclose(f);
        epd_display_file(out_path, orientation);
        unlink(out_path);
    }
    free(buf);
}

// Load /spiffs/config.json's "images" array and "enabled" per-image caption
// metadata, matching sd_cfg's schema in XIAO-EE04-7in3/config.py
// (DEFAULT_SD_CONFIG has "images": [] and "enabled": {...} beyond what
// config_store.h's slim sd_config_t struct tracks) so caption overlays can
// still be rendered the way main.py's render_and_sleep() does.
static cJSON *load_full_config_json(void) {
    FILE *f = fopen("/spiffs/config.json", "r");
    if (!f) return NULL;
    struct stat st;
    cJSON *json = NULL;
    if (fstat(fileno(f), &st) == 0) {
        char *buf = malloc(st.st_size + 1);
        if (buf) {
            fread(buf, 1, st.st_size, f);
            buf[st.st_size] = '\0';
            json = cJSON_Parse(buf);
            free(buf);
        }
    }
    fclose(f);
    return json;
}

static void resolve_image_path(const char *basename, const char *orientation, char *out, size_t out_len) {
    const char *suffix = (strstr(orientation, "landscape") != NULL) ? "_l.bin" : "_p.bin";
    snprintf(out, out_len, "/spiffs/%s%s", basename, suffix);
}

static void render_and_sleep(const char *img_path, const char *orientation, int sleep_interval) {
    int bat_pct = get_battery_pct();
    uint8_t *buf = malloc(EPD_BUF_SIZE);
    if (!buf) {
        go_to_sleep(sleep_interval);
        return;
    }

    FILE *f = fopen(img_path, "rb");
    if (!f) {
        free(buf);
        strcpy(fail_reason, "IMAGE READ FAILED");
        go_to_sleep(sleep_interval);
        return;
    }
    fread(buf, 1, EPD_BUF_SIZE, f);
    fclose(f);

    // Derive the playlist basename (strip dir, .bin, and _l/_p suffix) to
    // look up its caption_mode/description, exactly as main.py does.
    char base_name[128] = {0};
    const char *base = strrchr(img_path, '/');
    base = base ? base + 1 : img_path;
    strncpy(base_name, base, sizeof(base_name) - 1);
    char *dot = strrchr(base_name, '.');
    if (dot) *dot = '\0';
    size_t blen = strlen(base_name);
    if (blen >= 2 && (strcmp(base_name + blen - 2, "_l") == 0 || strcmp(base_name + blen - 2, "_p") == 0)) {
        base_name[blen - 2] = '\0';
    }

    const char *caption_mode = "title";
    const char *description = "";
    cJSON *full_cfg = load_full_config_json();
    if (full_cfg) {
        cJSON *enabled = cJSON_GetObjectItem(full_cfg, "enabled");
        if (cJSON_IsObject(enabled)) {
            cJSON *img_cfg = cJSON_GetObjectItem(enabled, base_name);
            if (cJSON_IsObject(img_cfg)) {
                cJSON *cm = cJSON_GetObjectItem(img_cfg, "caption_mode");
                if (cJSON_IsString(cm)) caption_mode = cm->valuestring;
                cJSON *d = cJSON_GetObjectItem(img_cfg, "description");
                if (cJSON_IsString(d)) description = d->valuestring;
            }
        }
    }

    display_overlay_battery_square(buf, bat_pct);
    display_overlay_caption(buf, img_path, caption_mode, description, strstr(orientation, "portrait") != NULL, bat_pct);
    if (strlen(fail_reason) > 0) {
        display_overlay_status(buf, fail_reason);
    }
    if (full_cfg) cJSON_Delete(full_cfg);

    const char *out_path = "/spiffs/render_out.bin";
    FILE *out_f = fopen(out_path, "wb");
    if (out_f) {
        fwrite(buf, 1, EPD_BUF_SIZE, out_f);
        fclose(out_f);
        epd_display_file(out_path, orientation);
        unlink(out_path);
    }
    free(buf);
    go_to_sleep(sleep_interval);
}

static void run_offline_fallback(void) {
    ESP_LOGI(TAG, "Entering offline fallback mode...");
    char img_path[160] = {0};

    cJSON *full_cfg = load_full_config_json();
    if (full_cfg) {
        cJSON *imgs = cJSON_GetObjectItem(full_cfg, "images");
        if (cJSON_IsArray(imgs) && cJSON_GetArraySize(imgs) > 0) {
            int idx = sd_cfg.image_index % cJSON_GetArraySize(imgs);
            cJSON *img = cJSON_GetArrayItem(imgs, idx);
            if (cJSON_IsString(img)) {
                resolve_image_path(img->valuestring, sd_cfg.orientation, img_path, sizeof(img_path));
            }
        }
        cJSON_Delete(full_cfg);
    }

    struct stat st;
    if (strlen(img_path) > 0 && stat(img_path, &st) == 0) {
        ESP_LOGI(TAG, "Offline image found: %s", img_path);
        render_and_sleep(img_path, sd_cfg.orientation, sd_cfg.sleep_interval);
        return;
    }

    ESP_LOGW(TAG, "No offline cached image to render");
    if (!wifi_ok) {
        char ap_name[64];
        snprintf(ap_name, sizeof(ap_name), "PicFrame-%s", mac_str);
        const char *lines[] = {
            "WIFI CONNECTION FAILED",
            wifi_cfg.ssid,
            "",
            "TO RECONFIGURE CONNECT TO:",
            ap_name,
            "VISIT PICFRAME.SETUP OR 192.168.4.1"
        };
        draw_message_screen(lines, 6, sd_cfg.orientation);
        wifi_start_ap_and_portal("wifi_failed");
        while (1) vTaskDelay(pdMS_TO_TICKS(1000)); // Sleep blocked in Portal Mode
    } else {
        const char *reason = (strlen(fail_reason) > 0) ? fail_reason : "";
        const char *lines[] = {
            "NO IMAGES CACHED",
            "",
            "TO ADD PICS VISIT:",
            wifi_cfg.server_url,
            "",
            reason
        };
        draw_message_screen(lines, (strlen(reason) > 0) ? 6 : 4, sd_cfg.orientation);
        go_to_sleep(sd_cfg.sleep_interval);
    }
}

static void run_connected_sequence(void) {
    ESP_LOGI(TAG, "Starting connected sequence...");
    api_client_init(wifi_cfg.server_url, mac_str, wifi_cfg.token);

    // 1. Sync NTP
    api_sync_ntp();

    // 2. Check update
    char update_url[256] = {0};
    if (api_check_update(HW_PROFILE, FIRMWARE_VERSION, update_url, sizeof(update_url))) {
        ESP_LOGI(TAG, "Update available: %s. Applying...", update_url);
        perform_ota_update(update_url);
    }

    // 3. Get daily-config
    daily_config_result_t dcfg = {0};
    if (api_get_daily_config(&dcfg, FIRMWARE_VERSION)) {
        wifi_cfg.landscape_flipped = dcfg.landscape_flipped;
        wifi_cfg.portrait_flipped = dcfg.portrait_flipped;
        bool flip_save_ok = config_save_wifi(&wifi_cfg);
        ESP_LOGI(TAG, "Flip-flags resave: %s (ssid=\"%s\")", flip_save_ok ? "ok" : "FAILED", wifi_cfg.ssid);

        // 4. Download zip if changed
        if (strcmp(dcfg.daily_zip_version, sd_cfg.daily_zip_version) != 0) {
            ESP_LOGI(TAG, "New zip version available: %s", dcfg.daily_zip_version);
            if (api_download_daily_zip(dcfg.daily_zip_version, "/spiffs/daily.zip")) {
                unzip_file("/spiffs/daily.zip", "/spiffs");
                unlink("/spiffs/daily.zip");
                strcpy(sd_cfg.daily_zip_version, dcfg.daily_zip_version);
                config_save_sd(&sd_cfg);
            }
        }
    } else {
        strcpy(fail_reason, "DAILY CONFIG FAILED");
        run_offline_fallback();
        return;
    }

    // 5. Refresh — skip=true. Unlike PhotoPainter's main.c (which passes
    // skip=false on its periodic wake), XIAO-EE04-7in3/main.py's periodic
    // wake path (run_connected_sequence, called on every timer wake) always
    // calls call_refresh(..., skip=True, ...) so the frame self-advances to
    // the next playlist image every wake instead of re-showing the same
    // one. This is a deliberate, previously-shipped server+firmware fix —
    // preserved here exactly, not a divergence to "fix".
    refresh_result_t ref = {0};
    if (api_refresh(true, get_battery_pct(), &ref)) {
        sd_cfg.image_index = ref.image_index;
        strncpy(sd_cfg.orientation, ref.orientation, sizeof(sd_cfg.orientation) - 1);
        sd_cfg.sleep_interval = ref.sleep_interval;
        config_save_sd(&sd_cfg);
    } else {
        strcpy(fail_reason, "REFRESH FAILED");
        run_offline_fallback();
        return;
    }

    // 6. Draw current image
    run_offline_fallback();
}

// KEY2: cycle orientation landscape -> portrait -> landscape-upside-down ->
// portrait-upside-down -> landscape, matching main.py's action_toggle_orientation().
static void action_toggle_orientation(void) {
    ESP_LOGI(TAG, "KEY2: toggling orientation");
    const char *next;
    if (strcmp(sd_cfg.orientation, "landscape") == 0) next = "portrait";
    else if (strcmp(sd_cfg.orientation, "portrait") == 0) next = "landscape-upside-down";
    else if (strcmp(sd_cfg.orientation, "landscape-upside-down") == 0) next = "portrait-upside-down";
    else if (strcmp(sd_cfg.orientation, "portrait-upside-down") == 0) next = "landscape";
    else next = "landscape";

    strncpy(sd_cfg.orientation, next, sizeof(sd_cfg.orientation) - 1);
    config_save_sd(&sd_cfg);

    const char *server_orient = (strstr(next, "portrait") != NULL) ? "portrait" : "landscape";
    api_client_init(wifi_cfg.server_url, mac_str, wifi_cfg.token);
    api_change_orientation(server_orient);

    ESP_LOGI(TAG, "Orientation -> %s — rebooting", next);
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

// KEY3: request the server to advance the playlist, then render whatever it
// picks, without running the full daily-config/update pipeline. Mirrors
// main.py's action_key_skip().
static void action_key_skip(void) {
    ESP_LOGI(TAG, "KEY3: requesting image skip");
    api_client_init(wifi_cfg.server_url, mac_str, wifi_cfg.token);
    api_sync_ntp();

    refresh_result_t ref = {0};
    if (api_refresh(true, get_battery_pct(), &ref)) {
        sd_cfg.image_index = ref.image_index;
        strncpy(sd_cfg.orientation, ref.orientation, sizeof(sd_cfg.orientation) - 1);
        sd_cfg.sleep_interval = ref.sleep_interval;
        config_save_sd(&sd_cfg);
        run_offline_fallback();
    } else {
        ESP_LOGW(TAG, "Key skip failed");
        go_to_sleep(sd_cfg.sleep_interval);
    }
}

void app_main(void) {
    // Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // No PMIC to initialize on this board (unlike PhotoPainter's AXP2101) —
    // the EPD's own power gate (TPS22916 on EPD_POWER_PIN) is toggled
    // per-frame by epd_7in3f.c instead.

    // Mount FS (SPIFFS is both the wifi-config store and, via
    // board_storage.c's board_mount_data_storage() override, the
    // image/playlist data store — this board has no SD card)
    config_init_fs();

    // Load configs
    config_load_wifi(&wifi_cfg);
    config_load_sd(&sd_cfg);

    wifi_init();
    wifi_get_mac_str(mac_str);

    // Check wake reason and button state.
    esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
    ESP_LOGI(TAG, "Wakeup cause: %d", cause);

    bool key1_pressed = (cause == ESP_SLEEP_WAKEUP_EXT0) || check_button(KEY1_PIN);
    bool key2_pressed = (cause == ESP_SLEEP_WAKEUP_EXT1) || check_button(KEY2_PIN);
    bool key3_pressed = check_button(KEY3_PIN); // no deep-sleep wake source, awake-only

    if (key2_pressed) {
        action_toggle_orientation();
        return; // esp_restart() above never returns, but keep the flow explicit
    }

    // KEY3 held at cold boot forces the setup portal even when WiFi is
    // already configured and would connect fine — mirrors PhotoPainter's
    // BOOT-button force_portal, and gives a recovery path (e.g. wrong
    // server URL, moved to new WiFi network) without wiping config over USB.
    bool force_portal = (cause == ESP_SLEEP_WAKEUP_UNDEFINED) && key3_pressed;

    if (force_portal || strlen(wifi_cfg.ssid) == 0) {
        char ap_name[64];
        snprintf(ap_name, sizeof(ap_name), "PicFrame-%s", mac_str);
        const char *lines[] = {
            "PICFRAME ONBOARDING",
            "CONNECT TO WI-FI AP:",
            ap_name,
            "VISIT PICFRAME.SETUP OR 192.168.4.1"
        };
        draw_message_screen(lines, 4, sd_cfg.orientation);
        wifi_start_ap_and_portal("setup");
        while (1) vTaskDelay(pdMS_TO_TICKS(1000));
    }

    // Try WiFi STA Connect
    wifi_ok = wifi_connect_sta(wifi_cfg.ssid, wifi_cfg.password, 15);

    if (key1_pressed) {
        // KEY1: forced full server check-in, mirroring action_pwr_checkin().
        if (wifi_ok) {
            run_connected_sequence();
        } else {
            strcpy(fail_reason, "WIFI CONNECTION TIMEOUT");
            run_offline_fallback();
        }
        return;
    }

    if (key3_pressed) {
        if (wifi_ok) {
            action_key_skip();
        } else {
            ESP_LOGW(TAG, "KEY3 skip requested but WiFi unavailable — offline fallback");
            strcpy(fail_reason, "WIFI CONNECTION TIMEOUT");
            run_offline_fallback();
        }
        return;
    }

    if (wifi_ok) {
        run_connected_sequence();
    } else {
        strcpy(fail_reason, "WIFI CONNECTION TIMEOUT");
        run_offline_fallback();
    }
}
