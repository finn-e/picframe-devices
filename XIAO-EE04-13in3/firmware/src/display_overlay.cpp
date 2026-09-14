#include "display_overlay.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>
#include <vector>

namespace DisplayOverlay {

namespace {

constexpr int kHalfW = kWidth / 2;                 // 600
constexpr size_t kHalfBytes = kHeight * kHalfW / 2; // 480,000 -- matches epd

// 5x7 font, ported verbatim from display_overlay.py's FONT dict. Each glyph
// is 5 column bytes; bit i of a column byte is row i (0 = top).
struct Glyph {
  char ch;
  uint8_t cols[5];
};

const Glyph kFont[] = {
    {'A', {0x7C, 0x12, 0x11, 0x12, 0x7C}}, {'B', {0x7F, 0x49, 0x49, 0x49, 0x36}},
    {'C', {0x3E, 0x41, 0x41, 0x41, 0x22}}, {'D', {0x7F, 0x41, 0x41, 0x22, 0x1C}},
    {'E', {0x7F, 0x49, 0x49, 0x49, 0x41}}, {'F', {0x7F, 0x09, 0x09, 0x09, 0x01}},
    {'G', {0x3E, 0x41, 0x49, 0x49, 0x7A}}, {'H', {0x7F, 0x08, 0x08, 0x08, 0x7F}},
    {'I', {0x00, 0x41, 0x7F, 0x41, 0x00}}, {'J', {0x20, 0x40, 0x41, 0x3F, 0x01}},
    {'K', {0x7F, 0x08, 0x14, 0x22, 0x41}}, {'L', {0x7F, 0x40, 0x40, 0x40, 0x40}},
    {'M', {0x7F, 0x02, 0x0C, 0x02, 0x7F}}, {'N', {0x7F, 0x04, 0x08, 0x10, 0x7F}},
    {'O', {0x3E, 0x41, 0x41, 0x41, 0x3E}}, {'P', {0x7F, 0x09, 0x09, 0x09, 0x06}},
    {'Q', {0x3E, 0x41, 0x51, 0x21, 0x5E}}, {'R', {0x7F, 0x09, 0x19, 0x29, 0x46}},
    {'S', {0x46, 0x49, 0x49, 0x49, 0x31}}, {'T', {0x01, 0x01, 0x7F, 0x01, 0x01}},
    {'U', {0x3F, 0x40, 0x40, 0x40, 0x3F}}, {'V', {0x1F, 0x20, 0x40, 0x20, 0x1F}},
    {'W', {0x7F, 0x20, 0x18, 0x20, 0x7F}}, {'X', {0x63, 0x14, 0x08, 0x14, 0x63}},
    {'Y', {0x07, 0x08, 0x70, 0x08, 0x07}}, {'Z', {0x61, 0x51, 0x49, 0x45, 0x43}},
    {'0', {0x3E, 0x51, 0x49, 0x45, 0x3E}}, {'1', {0x00, 0x42, 0x7F, 0x40, 0x00}},
    {'2', {0x42, 0x61, 0x51, 0x49, 0x46}}, {'3', {0x21, 0x41, 0x45, 0x4B, 0x31}},
    {'4', {0x18, 0x14, 0x12, 0x7F, 0x10}}, {'5', {0x27, 0x45, 0x45, 0x45, 0x39}},
    {'6', {0x3C, 0x4A, 0x49, 0x49, 0x30}}, {'7', {0x01, 0x71, 0x09, 0x05, 0x03}},
    {'8', {0x36, 0x49, 0x49, 0x49, 0x36}}, {'9', {0x06, 0x49, 0x49, 0x29, 0x1E}},
    {' ', {0x00, 0x00, 0x00, 0x00, 0x00}}, {'.', {0x00, 0x60, 0x60, 0x00, 0x00}},
    {'-', {0x08, 0x08, 0x08, 0x08, 0x08}}, {':', {0x00, 0x24, 0x24, 0x00, 0x00}},
    {'/', {0x20, 0x10, 0x08, 0x04, 0x02}}, {',', {0x00, 0x50, 0x30, 0x00, 0x00}},
    {'\'', {0x00, 0x05, 0x03, 0x00, 0x00}},
    {'(', {0x00, 0x1C, 0x22, 0x41, 0x00}}, {')', {0x00, 0x41, 0x22, 0x1C, 0x00}},
    {'!', {0x00, 0x00, 0x5F, 0x00, 0x00}}, {'?', {0x02, 0x01, 0x51, 0x09, 0x06}},
    {'_', {0x40, 0x40, 0x40, 0x40, 0x40}}, {'+', {0x08, 0x08, 0x3E, 0x08, 0x08}},
    {'#', {0x14, 0x7F, 0x14, 0x7F, 0x14}}, {'@', {0x3E, 0x41, 0x5D, 0x55, 0x5E}},
};
constexpr size_t kFontLen = sizeof(kFont) / sizeof(kFont[0]);

const Glyph& glyphFor(char c) {
  char up = (c >= 'a' && c <= 'z') ? (c - 'a' + 'A') : c;
  for (size_t i = 0; i < kFontLen; i++) {
    if (kFont[i].ch == up) return kFont[i];
  }
  for (size_t i = 0; i < kFontLen; i++) {
    if (kFont[i].ch == ' ') return kFont[i];
  }
  return kFont[0];
}

// Ported from display_overlay.py's _set_pixel: split left(CS_M)/right(CS_S)
// half layout, 4bpp packed, row-major within each half. Hardcoded to this
// board's 1200x1600/600/300 geometry (the Python's `width`/`height`
// parameters are vestigial -- every real call site uses the module
// defaults).
void setPixel(uint8_t* buf, int x, int y, uint8_t color) {
  if (x < 0 || x >= kWidth || y < 0 || y >= kHeight) return;
  size_t idx;
  int nibble;
  if (x < kHalfW) {
    idx = static_cast<size_t>(y) * (kHalfW / 2) + x / 2;
    nibble = x % 2;
  } else {
    idx = kHalfBytes + static_cast<size_t>(y) * (kHalfW / 2) + (x - kHalfW) / 2;
    nibble = (x - kHalfW) % 2;
  }
  uint8_t b = buf[idx];
  if (nibble == 0) {
    buf[idx] = (b & 0x0F) | (color << 4);
  } else {
    buf[idx] = (b & 0xF0) | color;
  }
}

constexpr int kCharW = 5;
constexpr int kSpacing = 1;

void renderGlyphAt(uint8_t* buf, const Glyph& g, int xOff, int y, int scale, uint8_t color) {
  for (int ci = 0; ci < 5; ci++) {
    uint8_t colVal = g.cols[ci];
    for (int ri = 0; ri < 7; ri++) {
      if (colVal & (1 << ri)) {
        for (int sx = 0; sx < scale; sx++) {
          for (int sy = 0; sy < scale; sy++) {
            setPixel(buf, xOff + ci * scale + sx, y + ri * scale + sy, color);
          }
        }
      }
    }
  }
}

void renderOutlinedGlyphAt(uint8_t* buf, const Glyph& g, int xOff, int y, int scale) {
  // Black outline pass (8-neighborhood), then white fill -- matches
  // _render_outlined_text_line_at exactly.
  for (int ci = 0; ci < 5; ci++) {
    uint8_t colVal = g.cols[ci];
    for (int ri = 0; ri < 7; ri++) {
      if (colVal & (1 << ri)) {
        for (int ox = -1; ox <= 1; ox++) {
          for (int oy = -1; oy <= 1; oy++) {
            if (ox != 0 || oy != 0) {
              for (int sx = 0; sx < scale; sx++) {
                for (int sy = 0; sy < scale; sy++) {
                  setPixel(buf, xOff + ci * scale + sx + ox, y + ri * scale + sy + oy, kBlack);
                }
              }
            }
          }
        }
      }
    }
  }
  for (int ci = 0; ci < 5; ci++) {
    uint8_t colVal = g.cols[ci];
    for (int ri = 0; ri < 7; ri++) {
      if (colVal & (1 << ri)) {
        for (int sx = 0; sx < scale; sx++) {
          for (int sy = 0; sy < scale; sy++) {
            setPixel(buf, xOff + ci * scale + sx, y + ri * scale + sy, kWhite);
          }
        }
      }
    }
  }
}

void renderOutlinedTextLineAt(uint8_t* buf, const std::string& text, int xStart, int y, int scale) {
  int xOff = xStart;
  for (char c : text) {
    renderOutlinedGlyphAt(buf, glyphFor(c), xOff, y, scale);
    xOff += (kCharW + kSpacing) * scale;
  }
}

void renderOutlinedTextLine(uint8_t* buf, const std::string& text, int y, int scale = 1,
                             int xCenter = -1) {
  int totalW = static_cast<int>(text.size()) * (kCharW + kSpacing) * scale;
  int xStart = (xCenter < 0) ? std::max(0, (kWidth - totalW) / 2)
                              : std::max(0, xCenter - totalW / 2);
  renderOutlinedTextLineAt(buf, text, xStart, y, scale);
}

std::string toUpperTrim(std::string s) {
  // trim
  size_t start = s.find_first_not_of(" \t\r\n");
  size_t end = s.find_last_not_of(" \t\r\n");
  s = (start == std::string::npos) ? "" : s.substr(start, end - start + 1);
  for (auto& c : s) c = toupper(static_cast<unsigned char>(c));
  return s;
}

std::string stripBinAndSuffix(std::string base) {
  if (base.size() >= 4 && base.compare(base.size() - 4, 4, ".bin") == 0) {
    base = base.substr(0, base.size() - 4);
  }
  static const char* kSuffixes[] = {"_l_u", "_l_f", "_p_u", "_p_f", "_l", "_p"};
  for (const char* suf : kSuffixes) {
    size_t slen = strlen(suf);
    if (base.size() >= slen && base.compare(base.size() - slen, slen, suf) == 0) {
      base = base.substr(0, base.size() - slen);
      break;
    }
  }
  return base;
}

std::string basenameOf(const char* path) {
  std::string p(path ? path : "");
  size_t slash = p.find_last_of('/');
  return (slash == std::string::npos) ? p : p.substr(slash + 1);
}

std::vector<std::string> wrapText(const std::string& text, size_t maxChars = 76) {
  std::vector<std::string> lines;
  std::vector<std::string> curr;
  size_t currLen = 0;
  size_t pos = 0;
  while (pos <= text.size()) {
    size_t next = text.find(' ', pos);
    std::string word = text.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
    if (!word.empty()) {
      size_t addLen = word.size() + (curr.empty() ? 0 : 1);
      if (currLen + addLen > maxChars && !curr.empty()) {
        std::string joined;
        for (size_t i = 0; i < curr.size(); i++) {
          if (i) joined += ' ';
          joined += curr[i];
        }
        lines.push_back(joined);
        curr.clear();
        curr.push_back(word);
        currLen = word.size();
      } else {
        curr.push_back(word);
        currLen += addLen;
      }
    }
    if (next == std::string::npos) break;
    pos = next + 1;
  }
  if (!curr.empty()) {
    std::string joined;
    for (size_t i = 0; i < curr.size(); i++) {
      if (i) joined += ' ';
      joined += curr[i];
    }
    lines.push_back(joined);
  }
  return lines;
}

// Deliberate deviation from display_overlay.py's own 80/60/20 thresholds:
// reuses xiao-common's Battery::kHighPct/kMidPct/kLowPct (60/40/20), per
// the porting brief's instruction to share the constants across boards.
// This is a visible, intentional behavior change from the working
// MicroPython build -- see this file's header comment and the porting
// report.
constexpr int kHighPct = 60;
constexpr int kMidPct = 40;
constexpr int kLowPct = 20;

constexpr int kBatSqSize = 6;
constexpr int kBatSqX = kWidth - kBatSqSize - 4;   // 1190
constexpr int kBatSqY = kHeight - kBatSqSize - 4;  // 1590

void applyCriticalBatteryBanner(uint8_t* buf) {
  constexpr int kBannerH = 14;
  constexpr int kBannerY = kHeight - kBannerH;
  for (int y = kBannerY; y < kHeight; y++) {
    for (int x = 0; x < kWidth; x++) {
      setPixel(buf, x, y, kRed);
    }
  }
  const char* msg = "LOW BATTERY: PLEASE PLUG INTO POWER";
  int xOff = std::max(0, (kWidth - static_cast<int>(strlen(msg)) * (kCharW + kSpacing)) / 2);
  int y = kBannerY + (kBannerH - 7) / 2;
  for (const char* p = msg; *p; p++) {
    renderGlyphAt(buf, glyphFor(*p), xOff, y, 1, kWhite);
    xOff += kCharW + kSpacing;
  }
}

}  // namespace

void applyBatterySquare(uint8_t* buf, int pct) {
  if (pct < 0) pct = 100;
  uint8_t color;
  if (pct >= 80) {
    color = kGreen;
  } else if (pct >= kHighPct) {
    color = kYellow;
  } else if (pct >= kLowPct) {
    color = kRed;
  } else {
    applyCriticalBatteryBanner(buf);
    return;
  }
  for (int dy = 0; dy < kBatSqSize; dy++) {
    for (int dx = 0; dx < kBatSqSize; dx++) {
      setPixel(buf, kBatSqX + dx, kBatSqY + dy, color);
    }
  }
}

void applyCaptionOverlay(uint8_t* buf, const char* filename, const char* mode,
                          const char* description, bool isPortrait, int /*batteryPct*/) {
  if (mode == nullptr || strcmp(mode, "none") == 0 || strlen(mode) == 0) return;

  std::string title = toUpperTrim(stripBinAndSuffix(basenameOf(filename)));
  std::string desc = toUpperTrim(std::string(description ? description : ""));

  if (strcmp(mode, "title") == 0) {
    renderOutlinedTextLine(buf, title, kHeight - 18);
    return;
  }
  if (strcmp(mode, "details") == 0) {
    if (desc.empty()) {
      renderOutlinedTextLine(buf, title, kHeight - 18);
      return;
    }
    if (!isPortrait) {
      renderOutlinedTextLine(buf, desc, kHeight - 18);
    } else {
      auto lines = wrapText(desc, 76);
      if (lines.size() > 3) lines.resize(3);
      if (lines.size() == 1) {
        renderOutlinedTextLine(buf, lines[0], kHeight - 18);
      } else {
        for (size_t i = 0; i < lines.size(); i++) {
          int y = kHeight - 12 - static_cast<int>(lines.size() - 1 - i) * 10;
          renderOutlinedTextLine(buf, lines[i], y);
        }
      }
    }
    return;
  }
  if (strcmp(mode, "title_details") == 0) {
    if (desc.empty()) {
      renderOutlinedTextLine(buf, title, kHeight - 18);
      return;
    }
    if (!isPortrait) {
      renderOutlinedTextLine(buf, desc, kHeight - 12);
      renderOutlinedTextLine(buf, title, kHeight - 22);
    } else {
      auto lines = wrapText(desc, 76);
      if (lines.size() > 3) lines.resize(3);
      for (size_t i = 0; i < lines.size(); i++) {
        int y = kHeight - 12 - static_cast<int>(lines.size() - 1 - i) * 10;
        renderOutlinedTextLine(buf, lines[i], y);
      }
      renderOutlinedTextLine(buf, title, kHeight - 12 - static_cast<int>(lines.size()) * 10);
    }
  }
}

void applyStatusOverlay(uint8_t* buf, const char* text) {
  if (text == nullptr || strlen(text) == 0) return;
  std::string t(text);
  if (t.size() > 196) t = t.substr(0, 196);
  for (auto& c : t) c = toupper(static_cast<unsigned char>(c));
  renderOutlinedTextLineAt(buf, t, 4, 8, 1);
}

void applyDebugOverlay(uint8_t* buf, std::initializer_list<const char*> lines) {
  constexpr int kGlyphStride = kCharW + kSpacing;  // 6
  constexpr int kLineHeight = 9;
  constexpr int kMarginRight = 4;
  constexpr int kMarginTop = 4;
  int y = kMarginTop;
  for (const char* line : lines) {
    if (line == nullptr || strlen(line) == 0) continue;
    std::string text(line);
    int w = static_cast<int>(text.size()) * kGlyphStride;
    int x = kWidth - kMarginRight - w;
    renderOutlinedTextLineAt(buf, text, x, y, 1);
    y += kLineHeight;
  }
}

void renderTextLine(uint8_t* buf, const char* text, int y, int scale) {
  std::string t(text ? text : "");
  int totalW = static_cast<int>(t.size()) * (kCharW + kSpacing) * scale;
  int xOff = std::max(0, (kWidth - totalW) / 2);
  for (char c : t) {
    renderGlyphAt(buf, glyphFor(c), xOff, y, scale, kBlack);
    xOff += (kCharW + kSpacing) * scale;
  }
}

}  // namespace DisplayOverlay
