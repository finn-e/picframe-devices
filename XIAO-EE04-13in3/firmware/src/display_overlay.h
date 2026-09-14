#pragma once
// ==========================================================================
// DisplayOverlay -- ported from XIAO-EE04-13in3/display_overlay.py.
// Renders directly into a 960,000-byte (EPD_WIDTH x EPD_HEIGHT, 4bpp,
// split left/right-half) buffer, the same layout epd.cpp's displayBuffer()
// expects.
//
// Battery-threshold constants intentionally reuse XiaoCommon::Battery's
// 60/40/20 thresholds rather than this board's own historical 80/60/20
// (display_overlay.py lines ~133-141). This is a deliberate, visible
// behavior change vs. the MicroPython build -- called out in the porting
// report, not silently swapped.
// ==========================================================================

#include <cstddef>
#include <cstdint>
#include <initializer_list>

#include "epd.h"

namespace DisplayOverlay {

constexpr int kWidth = EPD13in3e::kWidth;    // 1200
constexpr int kHeight = EPD13in3e::kHeight;  // 1600
constexpr size_t kFrameBytes = EPD13in3e::kFrameBytes;

// 6-color Spectra6 palette indices, matching display_overlay.py.
enum Color : uint8_t {
  kBlack = 0,
  kWhite = 1,
  kYellow = 2,
  kRed = 3,
  kBlue = 5,
  kGreen = 6,
};

// Battery indicator square, bottom-right corner. `pct` < 0 means unknown
// (treated as 100, matching battery_pct=None -> 100 in the Python).
void applyBatterySquare(uint8_t* buf, int pct);

// Bottom-of-frame caption. `mode` is one of "none" (or empty, no-op),
// "title", "details", "title_details". `isPortrait` selects the
// multi-line word-wrap layout used for tall images.
void applyCaptionOverlay(uint8_t* buf, const char* filename, const char* mode,
                          const char* description, bool isPortrait, int batteryPct);

// One outlined status line, top-left -- used to surface fail_reason.
void applyStatusOverlay(uint8_t* buf, const char* text);

// Right-aligned debug block, top-right corner, one line per string.
void applyDebugOverlay(uint8_t* buf, std::initializer_list<const char*> lines);

// Plain (non-outlined) centered text line -- used by the message screen.
void renderTextLine(uint8_t* buf, const char* text, int y, int scale = 1);

}  // namespace DisplayOverlay
