#ifndef EPD_7IN3F_H
#define EPD_7IN3F_H

#include <stdbool.h>

// Seeed EE04 board (XIAO ESP32-S3-Plus), Spectra 6 7.3" panel — same panel
// family as Waveshare PhotoPainter's epd_7in3f, different pinout and no
// PMIC: panel power is gated by a TPS22916 load switch on EPD_POWER_PIN
// instead of an AXP2101 rail.
#define EPD_SCK_PIN    7
#define EPD_MOSI_PIN   9
#define EPD_CS_PIN     44
#define EPD_DC_PIN     10
#define EPD_RST_PIN    38
#define EPD_BUSY_PIN   4    // active LOW (low = busy, high = ready)
#define EPD_POWER_PIN  43   // TPS22916 load-switch enable — HIGH to power panel

#define EPD_WIDTH     800
#define EPD_HEIGHT    480
#define EPD_BUF_SIZE  192000 // 800 * 480 / 2

bool epd_init(void);
void epd_display_file(const char *filepath, const char *orientation);
void epd_power_off(void);

#endif // EPD_7IN3F_H
