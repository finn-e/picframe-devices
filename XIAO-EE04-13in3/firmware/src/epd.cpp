#include "epd.h"

#include <LittleFS.h>

namespace {
constexpr uint32_t kSpiHz = 10000000;  // matches epd.py's baudrate=10_000_000
constexpr size_t kChunkSize = 4096;    // matches epd.py's bytearray(4096)
}  // namespace

EPD13in3e::EPD13in3e() : spi_(HSPI) {
  pinMode(kPowerPin, OUTPUT);
  digitalWrite(kPowerPin, HIGH);
  power_on_ = true;
  delay(50);  // matches epd.py's time.sleep_ms(50)

  pinMode(kDcPin, OUTPUT);
  pinMode(kCsMasterPin, OUTPUT);
  pinMode(kCsSlavePin, OUTPUT);
  pinMode(kRstPin, OUTPUT);
  pinMode(kBusyPin, INPUT_PULLUP);

  // sck, miso (unused, -1), mosi, ss (unused, -1) -- matches epd.py's
  // machine.SPI(1, sck=..., mosi=...) with no MISO line on this panel.
  spi_.begin(kSckPin, -1, kMosiPin, -1);

  csAll(1);
  digitalWrite(kDcPin, LOW);
  digitalWrite(kRstPin, HIGH);
  has_timeout_ = false;
}

void EPD13in3e::csAll(int val) {
  digitalWrite(kCsMasterPin, val);
  digitalWrite(kCsSlavePin, val);
}

void EPD13in3e::reset() {
  // Double-reset sequence required for dual-controller init (per epd.py's
  // _reset() comment citing the Waveshare spec) -- two full 1/0/1 cycles.
  digitalWrite(kRstPin, HIGH); delay(30);
  digitalWrite(kRstPin, LOW);  delay(30);
  digitalWrite(kRstPin, HIGH); delay(30);
  digitalWrite(kRstPin, LOW);  delay(30);
  digitalWrite(kRstPin, HIGH); delay(30);
}

void EPD13in3e::waitBusy(uint32_t timeoutMs) {
  if (has_timeout_) return;  // latched -- see epd.py's has_timeout behavior
  delay(20);
  uint32_t start = millis();
  while (digitalRead(kBusyPin) == LOW) {  // active LOW = busy
    delay(10);
    if (millis() - start > timeoutMs) {
      has_timeout_ = true;
      break;
    }
  }
}

void EPD13in3e::cmd(uint8_t c) {
  digitalWrite(kDcPin, LOW);
  spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
  spi_.transfer(c);
  spi_.endTransaction();
}

void EPD13in3e::data(const uint8_t* buf, size_t len) {
  digitalWrite(kDcPin, HIGH);
  spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
  spi_.writeBytes(const_cast<uint8_t*>(buf), len);
  spi_.endTransaction();
}

void EPD13in3e::data(uint8_t b) { data(&b, 1); }

void EPD13in3e::bothCmd(uint8_t c, const uint8_t* buf, size_t len) {
  csAll(0);
  cmd(c);
  if (buf != nullptr) data(buf, len);
  csAll(1);
}

void EPD13in3e::masterCmd(uint8_t c, const uint8_t* buf, size_t len) {
  digitalWrite(kCsMasterPin, LOW);
  cmd(c);
  if (buf != nullptr) data(buf, len);
  csAll(1);  // epd.py's _master() raises BOTH CS lines on exit, not just M
}

void EPD13in3e::init() {
  reset();

  // AN_TM (0x74) -- analog timing; Master only.
  {
    static const uint8_t v[] = {0xC0, 0x1C, 0x1C, 0xCC, 0xCC, 0xCC, 0x15, 0x15, 0x55};
    masterCmd(0x74, v, sizeof(v));
  }
  // CMD66 / CMDH (0xF0) -- panel header; both.
  {
    static const uint8_t v[] = {0x49, 0x55, 0x13, 0x5D, 0x05, 0x10};
    bothCmd(0xF0, v, sizeof(v));
  }
  // PSR (0x00); both.
  {
    static const uint8_t v[] = {0xDF, 0x69};
    bothCmd(0x00, v, sizeof(v));
  }
  // CDI (0x50); both.
  {
    static const uint8_t v[] = {0xF7};
    bothCmd(0x50, v, sizeof(v));
  }
  // TCON (0x60); both.
  {
    static const uint8_t v[] = {0x03, 0x03};
    bothCmd(0x60, v, sizeof(v));
  }
  // AGID (0x86); both.
  bothCmd(0x86, (const uint8_t[]){0x10}, 1);
  // PWS (0xE3); both.
  bothCmd(0xE3, (const uint8_t[]){0x22}, 1);
  // CCSET (0xE0); both.
  bothCmd(0xE0, (const uint8_t[]){0x01}, 1);
  // TRES (0x61) -- resolution 1200x1600; both. (0x04B0 = 1200, 0x0640 = 1600
  // -- independent hardware confirmation of the panel's true orientation.)
  {
    static const uint8_t v[] = {0x04, 0xB0, 0x06, 0x40};
    bothCmd(0x61, v, sizeof(v));
  }
  // PWR (0x01); Master only.
  {
    static const uint8_t v[] = {0x0F, 0x00, 0x28, 0x2C, 0x28, 0x38};
    masterCmd(0x01, v, sizeof(v));
  }
  // EN_BUF (0xB6); Master only.
  masterCmd(0xB6, (const uint8_t[]){0x07}, 1);
  // BTST_P (0x06); Master only.
  {
    static const uint8_t v[] = {0xE8, 0x28};
    masterCmd(0x06, v, sizeof(v));
  }
  // BOOST_VDDP_EN (0xB7); Master only.
  masterCmd(0xB7, (const uint8_t[]){0x01}, 1);
  // BTST_N (0x05); Master only.
  {
    static const uint8_t v[] = {0xE8, 0x28};
    masterCmd(0x05, v, sizeof(v));
  }
  // BUCK_BOOST_VDDN (0xB0); Master only.
  masterCmd(0xB0, (const uint8_t[]){0x01}, 1);
  // TFT_VCOM_POWER (0xB1); Master only.
  masterCmd(0xB1, (const uint8_t[]){0x02}, 1);
}

void EPD13in3e::turnOnDisplay() {
  // PON (0x04)
  bothCmd(0x04);
  waitBusy();

  delay(50);

  // DRF (0x12) -- display refresh
  bothCmd(0x12, (const uint8_t[]){0x00}, 1);
  waitBusy(60000);

  // POF (0x02) -- power off; no busy wait after POF, per the C++ reference
  // driver epd.py cites.
  bothCmd(0x02, (const uint8_t[]){0x00}, 1);
}

void EPD13in3e::beginFrame(int csPin) {
  digitalWrite(csPin, LOW);
  cmd(0x10);  // DTM -- start RAM write
  digitalWrite(kDcPin, HIGH);
}

void EPD13in3e::endFrame() {
  csAll(1);
  digitalWrite(kDcPin, LOW);
}

void EPD13in3e::streamHalf(const uint8_t* buf, File* file, size_t len) {
  // CS is held low across the *entire* half (one logical SPI transfer),
  // matching epd.py's begin_frame()/loop/end_frame() structure -- do not
  // toggle CS per chunk. beginTransaction/endTransaction wrap each 4KB
  // write only for bus arbitration bookkeeping; DC/CS state is untouched
  // by them.
  size_t remaining = len;
  uint8_t chunk[kChunkSize];
  size_t offset = 0;
  digitalWrite(kDcPin, HIGH);
  while (remaining > 0) {
    size_t toWrite = remaining < kChunkSize ? remaining : kChunkSize;
    const uint8_t* src;
    if (buf != nullptr) {
      src = buf + offset;
    } else {
      size_t n = file->read(chunk, toWrite);
      if (n == 0) break;
      toWrite = n;
      src = chunk;
    }
    spi_.beginTransaction(SPISettings(kSpiHz, MSBFIRST, SPI_MODE0));
    spi_.writeBytes(const_cast<uint8_t*>(src), toWrite);
    spi_.endTransaction();
    offset += toWrite;
    remaining -= toWrite;
  }
}

void EPD13in3e::displayBuffer(const uint8_t* buf, size_t len) {
  if (len != kFrameBytes) return;
  init();

  // Left half (CS_M): bytes [0, 480000)
  beginFrame(kCsMasterPin);
  streamHalf(buf, nullptr, kHalfBytes);
  endFrame();

  // Right half (CS_S): bytes [480000, 960000)
  beginFrame(kCsSlavePin);
  streamHalf(buf + kHalfBytes, nullptr, kHalfBytes);
  endFrame();

  turnOnDisplay();

  // Panel controller deep-sleep, both controllers.
  bothCmd(0x07, (const uint8_t[]){0xA5}, 1);

  // Cut panel power via TPS22916, on every exit path (battery device).
  digitalWrite(kPowerPin, LOW);
  power_on_ = false;
}

bool EPD13in3e::displayFile(const char* path) {
  File f = LittleFS.open(path, "r");
  if (!f) {
    digitalWrite(kPowerPin, LOW);
    power_on_ = false;
    return false;
  }

  init();

  // Left half (CS_M): first 480,000 bytes of the file, bounded explicitly
  // -- matches epd.py's bytes_left counter for the left half. (The Python
  // right-half loop instead reads to EOF with no counter; we bound both
  // halves explicitly here since we reopen/seek for the right half too.)
  beginFrame(kCsMasterPin);
  streamHalf(nullptr, &f, kHalfBytes);
  endFrame();

  // Right half (CS_S): bytes [480000, 960000).
  f.seek(kHalfBytes);
  beginFrame(kCsSlavePin);
  streamHalf(nullptr, &f, kHalfBytes);
  endFrame();

  f.close();

  turnOnDisplay();

  bothCmd(0x07, (const uint8_t[]){0xA5}, 1);

  digitalWrite(kPowerPin, LOW);
  power_on_ = false;
  return true;
}
