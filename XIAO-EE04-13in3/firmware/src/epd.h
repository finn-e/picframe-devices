#pragma once
// ==========================================================================
// EPD_13in3e -- dual-controller driver for the Seeed EE02 board's 13.3"
// Spectra6 panel (1200x1600 physical, portrait-native).
//
// Ported directly from XIAO-EE04-13in3/epd.py (MicroPython, proven on real
// hardware). NOT based on Seeed_GFX2 -- this streams the raw 4bpp .bin
// image straight from flash/PSRAM to SPI in fixed chunks, exactly like the
// Python driver, so it never needs a full-frame SPI-side buffer.
//
// Dual controller layout: CS_M (left half, cols 0-599) and CS_S (right
// half, cols 600-1199) share SCK/MOSI/DC/RST/BUSY. display_file()'s two
// halves are sent SEQUENTIALLY -- CS_M held low for the entire 480,000-byte
// left half, then CS_S held low for the entire 480,000-byte right half --
// NOT interleaved row-by-row. See epd.cpp for the byte-for-byte port notes.
// ==========================================================================

#include <Arduino.h>
#include <FS.h>
#include <SPI.h>

class EPD13in3e {
 public:
  // Physical panel dimensions (portrait-native).
  static constexpr int kWidth = 1200;
  static constexpr int kHeight = 1600;
  static constexpr size_t kHalfLineBytes = kWidth / 4;                    // 300
  static constexpr size_t kHalfBytes = kHeight * kHalfLineBytes;          // 480,000
  static constexpr size_t kFrameBytes = kHalfBytes * 2;                   // 960,000

  // Pin assignments -- confirmed from Seeed_GFX Setup510 for this board,
  // ported verbatim from epd.py's module-level constants.
  static constexpr int kSckPin = 7;
  static constexpr int kMosiPin = 9;
  static constexpr int kCsMasterPin = 44;  // left half (cols 0-599)
  static constexpr int kCsSlavePin = 41;   // right half (cols 600-1199)
  static constexpr int kDcPin = 10;
  static constexpr int kRstPin = 38;   // shared between both controllers
  static constexpr int kBusyPin = 4;   // shared; active LOW (low = busy)
  static constexpr int kPowerPin = 43; // TPS22916 load-switch enable

  EPD13in3e();

  // Streams a 960,000-byte 4bpp RAW bitstream already resident in memory
  // (typically the PSRAM-backed frame buffer main.cpp assembles overlays
  // into) directly to the panel, skipping any intermediate file write.
  // `len` must be exactly kFrameBytes; anything else is rejected (no-op).
  void displayBuffer(const uint8_t* buf, size_t len);

  // Streams a 960,000-byte 4bpp RAW bitstream file from LittleFS to the
  // panel in fixed 4KB chunks -- the no-PSRAM / no-overlay fallback path,
  // equivalent to epd.py's display_file(filepath).
  bool displayFile(const char* path);

  // True if the last _wait_busy() call timed out. Once set it latches (see
  // epd.py's `has_timeout`): every subsequent wait returns immediately
  // instead of blocking another 30-60s against a dead panel.
  bool hasTimedOut() const { return has_timeout_; }

 private:
  void reset();
  void waitBusy(uint32_t timeoutMs = 30000);
  void csAll(int val);
  void cmd(uint8_t c);
  void data(const uint8_t* buf, size_t len);
  void data(uint8_t b);
  void bothCmd(uint8_t c, const uint8_t* buf = nullptr, size_t len = 0);
  void masterCmd(uint8_t c, const uint8_t* buf = nullptr, size_t len = 0);
  void init();
  void turnOnDisplay();
  void beginFrame(int csPin);
  void endFrame();
  // Streams exactly `len` bytes to whichever CS is currently held low, in
  // fixed 4KB chunks, from either a RAM buffer or an open LittleFS file
  // (exactly one of `buf`/`file` is non-null).
  void streamHalf(const uint8_t* buf, File* file, size_t len);

  SPIClass spi_;
  bool has_timeout_ = false;
  bool power_on_ = false;
};
