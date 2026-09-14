#ifndef BATTERY_H
#define BATTERY_H

#include <stdbool.h>

// XIAO ESP32-S3-Plus on EE04 board — no PMIC. Battery percentage is derived
// from an ADC read on GPIO1 through a voltage divider, gated by GPIO6.
// Returns -1 on error (ported from MicroPython battery.py, which returns
// None on error — callers here treat -1 the same way the C main.c already
// treats "unknown battery" (e.g. display_overlay's battery_pct < 0 clamps
// it to 100%).
int battery_get_percentage(void);

// Always returns false — this board has no USB-presence sense pin. This
// mirrors XIAO-EE04-7in3/battery.py::is_usb_connected(), which is
// deliberately always False so go_to_sleep() always performs a true deep
// sleep even with USB power attached (the "safe" choice for a deployed
// frame).
bool battery_is_usb_connected(void);

#endif // BATTERY_H
