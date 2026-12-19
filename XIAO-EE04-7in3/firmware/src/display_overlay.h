#pragma once
// ==========================================================================
// DisplayOverlay -- Arduino/C++ port of generic/display_overlay.py.
//
// Operates directly on a 192,000-byte 4bpp-packed landscape buffer (two
// pixels per byte, high nibble = even x). Battery threshold constants are
// NOT redefined here -- they are reused from XiaoCommon::Battery
// (kCriticalBatteryPct/kLowPct/kMidPct/kHighPct) per the porting brief.
// ==========================================================================

#include <Arduino.h>
#include <cstdint>
#include <vector>

namespace DisplayOverlay {

constexpr int kColBlack = 0;
constexpr int kColWhite = 1;
constexpr int kColYellow = 2;
constexpr int kColRed = 3;
constexpr int kColBlue = 5;
constexpr int kColGreen = 6;

constexpr int kWidth = 800;
constexpr int kHeight = 480;

// Renders the battery indicator: a 6x6 square 4px from bottom-right
// (green >=60%, yellow 40-59%, red 20-39%), or a full-width red critical
// banner with a warning message when battery_pct < 20 (or unknown / -1,
// mirrors Python's `battery_pct is None` -> treated as 100). Returns false
// when the critical banner was drawn (callers shift other content up by
// BANNER_H), true otherwise.
bool applyBatterySquare(uint8_t* buf, int batteryPct);

// Paints a caption (none/title/details/title_details) centered at the
// bottom of the canvas. `filename` is the on-device .bin path; the title
// is derived from its basename exactly like apply_caption_overlay().
// `shiftForCriticalBattery` should be true iff batteryPct is known and
// below the critical threshold (mirrors the Python shift-up-by-BANNER_H
// logic), matching the caller's own applyBatterySquare() result.
void applyCaptionOverlay(uint8_t* buf, const String& filename, const String& mode,
                          const String& description, bool isPortrait,
                          bool shiftForCriticalBattery);

// Draws one outlined status line at the top-left (x=4, y=8), truncated to
// 78 chars. Call after applyBatterySquare when a fail/error reason is set.
void applyStatusOverlay(uint8_t* buf, const String& text);

// Renders a small block of right-aligned debug lines in the upper-right
// corner of the physical (landscape) buffer, regardless of orientation.
void applyDebugOverlay(uint8_t* buf, const String* lines, size_t count);

// Renders a horizontally-centered outlined text line at physical row `y`
// (landscape buffer coordinates). Used by _draw_message_screen's landscape
// path.
void renderOutlinedTextLine(uint8_t* buf, const String& text, int y, int scale = 1);

// Renders a horizontally-centered outlined text line at *visual* portrait
// row `vy` (0..799), mapped onto the physical 800x480 landscape buffer via
// the same 270-degree packing the server uses: visual (vx,vy) -> physical
// (width-1-vy, vx). Used by _draw_message_screen's portrait path.
void renderOutlinedTextLinePortrait(uint8_t* buf, const String& text, int vy, int scale = 1);

struct StatusImageItem {
  String label;
  String path;
};

struct StatusScreenInfo {
  String deviceName;
  String ownerUsername;
  String playlistName;
  String mac;
  String fwVersion;
  String ssid;
  String lastIp;
  String serverHost;
  bool paired = false;
  String orientation;
  uint32_t sleepInterval = 900;
  int batteryPct = -1;
  float batteryVolts = 0.0f;
  int currentIndex = 0;
  std::vector<StatusImageItem> images;
};

// Renders a full-frame status dashboard (header with device name + battery,
// owner/playlist/network/firmware metadata, thumbnail grid of loaded images
// from LittleFS, and button legend footer). Supports both landscape and
// portrait orientations.
void renderStatusScreen(uint8_t* buf, const StatusScreenInfo& info);

}  // namespace DisplayOverlay
