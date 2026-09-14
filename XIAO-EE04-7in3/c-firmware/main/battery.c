#include "battery.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "Battery";

// Ported from XIAO-EE04-7in3/battery.py — see that file's module docstring
// for the rationale (raw ADC + fixed VREF over-reads on this attenuation,
// so calibrated microvolts via adc_cali are used instead).
#define ADC_PIN     ADC_CHANNEL_0 // GPIO1 (A0) on ESP32-S3
#define ADC_UNIT    ADC_UNIT_1
#define ENABLE_PIN  6             // A5/D5 — must be HIGH before ADC read

#define V_MIN   3.3f  // 0%
#define V_MAX   4.2f  // 100%
#define SCALE   7.16f // EE04 schematic ~100k/620k divider

int battery_get_percentage(void) {
    esp_err_t ret;
    adc_oneshot_unit_handle_t adc_handle = NULL;
    adc_cali_handle_t cali_handle = NULL;
    int pct = -1;

    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << ENABLE_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };
    gpio_config(&io_conf);
    gpio_set_level(ENABLE_PIN, 1);
    vTaskDelay(pdMS_TO_TICKS(10)); // let the voltage settle

    adc_oneshot_unit_init_cfg_t init_cfg = { .unit_id = ADC_UNIT };
    ret = adc_oneshot_new_unit(&init_cfg, &adc_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_new_unit failed: %s", esp_err_to_name(ret));
        gpio_set_level(ENABLE_PIN, 0);
        return -1;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12, // renamed from ADC_ATTEN_DB_11 in IDF v5.x
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    ret = adc_oneshot_config_channel(adc_handle, ADC_PIN, &chan_cfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "adc_oneshot_config_channel failed: %s", esp_err_to_name(ret));
        adc_oneshot_del_unit(adc_handle);
        gpio_set_level(ENABLE_PIN, 0);
        return -1;
    }

    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT,
        .chan = ADC_PIN,
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_DEFAULT,
    };
    bool calibrated = (adc_cali_create_scheme_curve_fitting(&cali_cfg, &cali_handle) == ESP_OK);

    int raw = 0;
    ret = adc_oneshot_read(adc_handle, ADC_PIN, &raw);
    if (ret == ESP_OK) {
        int mv = 0;
        if (calibrated && adc_cali_raw_to_voltage(cali_handle, raw, &mv) == ESP_OK) {
            float voltage = (mv / 1000.0f) * SCALE;
            ESP_LOGI(TAG, "battery: raw=%d mv=%d voltage=%.3fV", raw, mv, voltage);
            float f_pct = (voltage - V_MIN) / (V_MAX - V_MIN) * 100.0f;
            if (f_pct < 0) f_pct = 0;
            if (f_pct > 100) f_pct = 100;
            pct = (int)f_pct;
        } else {
            ESP_LOGW(TAG, "ADC calibration unavailable, raw=%d", raw);
        }
    } else {
        ESP_LOGE(TAG, "adc_oneshot_read failed: %s", esp_err_to_name(ret));
    }

    gpio_set_level(ENABLE_PIN, 0);
    if (cali_handle) adc_cali_delete_scheme_curve_fitting(cali_handle);
    adc_oneshot_del_unit(adc_handle);

    return pct;
}

bool battery_is_usb_connected(void) {
    return false;
}
