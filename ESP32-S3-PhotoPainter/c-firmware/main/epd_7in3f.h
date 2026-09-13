#ifndef EPD_7IN3F_H
#define EPD_7IN3F_H

#include <stdbool.h>

#define EPD_DC_PIN    8
#define EPD_CS_PIN    9
#define EPD_SCK_PIN   10
#define EPD_MOSI_PIN  11
#define EPD_RST_PIN   12
#define EPD_BUSY_PIN  13
// No dedicated load-switch GPIO on this board (that's the XIAO EE04/EE02
// TPS22916 pin, GPIO43 — wrong board). PhotoPainter's EPD_VCC is powered via
// the AXP2101 PMIC's ALDO3 rail, already enabled by axp2101_init().

#define EPD_WIDTH     800
#define EPD_HEIGHT    480
#define EPD_BUF_SIZE  192000 // 800 * 480 / 2

bool epd_init(void);
void epd_display_file(const char *filepath, const char *orientation);
void epd_power_off(void);

#endif // EPD_7IN3F_H
