#include "epd.h"

#include <LittleFS.h>

namespace {

// The new 3D-printed case mounts the board turned 180 degrees from the original
// mount, so everything is drawn flipped by default. false = original mount.
constexpr bool kPanelMountedFlipped = true;
constexpr uint32_t kSpiHz = 10000000;
}

Epd7in3f::Epd7in3f() : spi_(FSPI) {
  pinMode(kPowerPin, OUTPUT);
  digitalWrite(kPowerPin, HIGH);
  delay(50);

  pinMode(kDcPin, OUTPUT);
  pinMode(kCsPin, OUTPUT);
  pinMode(kRstPin, OUTPUT);
  pinMode(kBusyPin, INPUT_PULLUP);

  // Manual CS: pass -1 for the SPI-hardware CS pin so the driver's own
  // digitalWrite(cs, ...) fully controls the chip-select window, exactly
  // like epd.py's bit-banged cs.value() around each send_command/
  // send_data/streaming write.
  spi_.begin(kSckPin, -1 /* MISO unused */, kMosiPin, -1 /* CS unused */);

  digitalWrite(kCsPin, HIGH);
  digitalWrite(kDcPin, LOW);
  digitalWrite(kRstPin, HIGH);
}

void Epd7in3f::reset() {
  digitalWrite(kRstPin, HIGH);
  delay(50);
  digitalWrite(kRstPin, LOW);
  delay(20);
  digitalWrite(kRstPin, HIGH);
  delay(50);
}

void Epd7in3f::readBusy(uint32_t timeoutMs) {
  if (hasTimeout_) return;
  delay(200);
  uint32_t start = millis();
  while (digitalRead(kBusyPin) == LOW) {
    if (onPoll_) onPoll_();
    delay(10);
    if (millis() - start > timeoutMs) {
      Serial.printf("EPD busy timeout (%us)!\n", timeoutMs / 1000);
      hasTimeout_ = true;
      break;
    }
  }
}

void Epd7in3f::sendCommand(uint8_t cmd) {
  digitalWrite(kDcPin, LOW);
  digitalWrite(kCsPin, LOW);
  spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
  spi_.transfer(cmd);
  spi_.endTransaction();
  digitalWrite(kCsPin, HIGH);
}

void Epd7in3f::sendData(uint8_t data) {
  digitalWrite(kDcPin, HIGH);
  digitalWrite(kCsPin, LOW);
  spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
  spi_.transfer(data);
  spi_.endTransaction();
  digitalWrite(kCsPin, HIGH);
}

void Epd7in3f::sendData(const uint8_t* data, size_t len) {
  digitalWrite(kDcPin, HIGH);
  digitalWrite(kCsPin, LOW);
  spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
  spi_.writeBytes(data, len);
  spi_.endTransaction();
  digitalWrite(kCsPin, HIGH);
}

void Epd7in3f::init() {
  // Spectra 6 init sequence -- identical to Waveshare 7.3" ED2208, ported
  // byte-for-byte from epd.py's init().
  reset();
  readBusy();
  delay(50);

  sendCommand(0xAA);  // CMDH
  {
    uint8_t d[] = {0x49, 0x55, 0x20, 0x08, 0x09, 0x18};
    sendData(d, sizeof(d));
  }

  sendCommand(0x01);
  sendData((uint8_t)0x3F);

  sendCommand(0x00);
  {
    uint8_t d[] = {0x5F, 0x69};
    sendData(d, sizeof(d));
  }

  sendCommand(0x03);
  {
    uint8_t d[] = {0x00, 0x54, 0x00, 0x44};
    sendData(d, sizeof(d));
  }

  sendCommand(0x05);
  {
    uint8_t d[] = {0x40, 0x1F, 0x1F, 0x2C};
    sendData(d, sizeof(d));
  }

  sendCommand(0x06);
  {
    uint8_t d[] = {0x6F, 0x1F, 0x17, 0x49};
    sendData(d, sizeof(d));
  }

  sendCommand(0x08);
  {
    uint8_t d[] = {0x6F, 0x1F, 0x1F, 0x22};
    sendData(d, sizeof(d));
  }

  sendCommand(0x30);
  sendData((uint8_t)0x03);

  sendCommand(0x50);
  sendData((uint8_t)0x3F);

  sendCommand(0x60);
  {
    uint8_t d[] = {0x02, 0x00};
    sendData(d, sizeof(d));
  }

  sendCommand(0x61);
  {
    uint8_t d[] = {0x03, 0x20, 0x01, 0xE0};  // 800 x 480
    sendData(d, sizeof(d));
  }

  sendCommand(0x84);
  sendData((uint8_t)0x01);

  sendCommand(0xE3);
  sendData((uint8_t)0x2F);

  sendCommand(0x04);  // PWR_ON
  readBusy();
}

void Epd7in3f::turnOnDisplay() {
  sendCommand(0x04);  // POWER_ON
  readBusy();

  sendCommand(0x06);
  {
    uint8_t d[] = {0x6F, 0x1F, 0x17, 0x49};
    sendData(d, sizeof(d));
  }

  sendCommand(0x12);  // DISPLAY_REFRESH
  sendData((uint8_t)0x00);
  readBusy(30000);

  sendCommand(0x02);  // POWER_OFF
  sendData((uint8_t)0x00);
  readBusy();
}

bool Epd7in3f::displayFile(const char* filepath, const String& orientation,
                           PollCallback onPoll,
                           AbortCheckCallback shouldAbortBeforeRefresh) {
  onPoll_ = onPoll;
  init();
  sendCommand(0x10);  // Write RAM

  File f = LittleFS.open(filepath, "r");
  if (!f) {
    Serial.printf("EPD: failed to open %s\n", filepath);
    onPoll_ = nullptr;
    return false;
  }

  digitalWrite(kDcPin, HIGH);
  digitalWrite(kCsPin, LOW);
  spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));

  // Baseline (from epd.py, the live behaviour on the ORIGINAL mount):
  // rotate_180 = orientation does NOT contain "upside-down". That looks
  // backwards but was correct for the old case. The current 3D-printed case
  // seats the board turned 180 degrees, so kPanelMountedFlipped inverts the
  // result: "landscape" (and every orientation, incl. the setup/message
  // screens) now comes out the right way up. Set it false for the old mount.
  bool rotate180 =
      (orientation.indexOf("upside-down") < 0) != kPanelMountedFlipped;

  if (rotate180) {
    const size_t kChunkSize = 4000;
    const int kNumChunks = 48;  // 4000 * 48 == kFrameBytes (192000)
    uint8_t chunk[kChunkSize];
    for (int chunkIdx = kNumChunks - 1; chunkIdx >= 0; --chunkIdx) {
      if (onPoll_) onPoll_();
      f.seek((uint32_t)chunkIdx * kChunkSize, SeekSet);
      f.read(chunk, kChunkSize);
      for (size_t j = 0; j < kChunkSize / 2; ++j) {
        uint8_t b1 = chunk[j];
        uint8_t b2 = chunk[kChunkSize - 1 - j];
        chunk[j] = ((b2 & 0x0F) << 4) | (b2 >> 4);
        chunk[kChunkSize - 1 - j] = ((b1 & 0x0F) << 4) | (b1 >> 4);
      }
      spi_.writeBytes(chunk, kChunkSize);
    }
  } else {
    uint8_t chunk[4096];
    size_t n;
    while ((n = f.read(chunk, sizeof(chunk))) > 0) {
      if (onPoll_) onPoll_();
      spi_.writeBytes(chunk, n);
    }
  }
  f.close();

  spi_.endTransaction();
  digitalWrite(kCsPin, HIGH);

  if (shouldAbortBeforeRefresh && shouldAbortBeforeRefresh()) {
    sendCommand(0x02);  // POWER_OFF
    sendData((uint8_t)0x00);
    readBusy();
    sendCommand(0x07);  // Deep Sleep
    sendData((uint8_t)0xA5);
    digitalWrite(kPowerPin, LOW);
    onPoll_ = nullptr;
    return false;
  }

  turnOnDisplay();

  // Panel controller deep-sleep.
  sendCommand(0x07);  // Deep Sleep
  sendData((uint8_t)0xA5);

  // Cut panel power via TPS22916.
  digitalWrite(kPowerPin, LOW);
  onPoll_ = nullptr;
  return true;
}
