#pragma once
// ==========================================================================
// Epd7in3f — Arduino/C++ port of XIAO-EE04-7in3/epd.py.
//
// Streams a 192,000-byte 4bpp RAW bitstream from a LittleFS file straight
// to the panel over SPI in small fixed chunks, never buffering a full
// frame -- deliberately NOT using Seeed_GFX's canvas/framebuffer approach,
// to keep RAM/energy cheap on this no-PSRAM, battery/deep-sleep board.
//
// Pins (Seeed XIAO ESP32-S3 Plus on EE04 board):
//   SCK=GPIO7 MOSI=GPIO9 CS=GPIO44 DC=GPIO10 RST=GPIO38 BUSY=GPIO4 (active LOW)
//   Power-gate (TPS22916 load switch) = GPIO43, HIGH=on / LOW=sleep.
// Resolution 800x480, 6-color Spectra panel, same init sequence as the
// Waveshare 7.3" ED2208.
// ==========================================================================

#include <Arduino.h>
#include <SPI.h>

class Epd7in3f {
 public:
  static constexpr int kSckPin = 7;
  static constexpr int kMosiPin = 9;
  static constexpr int kCsPin = 44;
  static constexpr int kDcPin = 10;
  static constexpr int kRstPin = 38;
  static constexpr int kBusyPin = 4;    // active LOW
  static constexpr int kPowerPin = 43;  // HIGH = panel powered

  static constexpr int kWidth = 800;
  static constexpr int kHeight = 480;
  static constexpr size_t kFrameBytes = 192000;  // 800*480*4bpp/8

  Epd7in3f();

  using PollCallback = void (*)();
  using AbortCheckCallback = bool (*)();

  // Streams `filepath` (a LittleFS path to a 192,000-byte 4bpp RAW
  // bitstream) to the panel, running the full init -> write RAM -> refresh
  // -> deep-sleep -> power-cut sequence exactly like display_file() in
  // epd.py. `orientation` selects the 180-degree rotation-on-the-fly path
  // (rotate_180 = orientation does NOT contain "upside-down" -- ported
  // verbatim, this is the live working behavior even though it reads
  // backwards).
  // Optional callbacks allow polling inputs during busy waits / streaming
  // and aborting cleanly before DISPLAY_REFRESH (0x12) without cutting
  // panel power mid-waveform.
  bool displayFile(const char* filepath, const String& orientation,
                   PollCallback onPoll = nullptr,
                   AbortCheckCallback shouldAbortBeforeRefresh = nullptr);

 private:
  SPIClass spi_;
  bool hasTimeout_ = false;  // sticky latch, mirrors epd.py's self.has_timeout
  PollCallback onPoll_ = nullptr;

  void reset();
  void readBusy(uint32_t timeoutMs = 3000);
  void sendCommand(uint8_t cmd);
  void sendData(uint8_t data);
  void sendData(const uint8_t* data, size_t len);
  void init();
  void turnOnDisplay();
  void spiBeginTransfer();
  void spiEndTransfer();
};
