#include "display_overlay.h"

#include "battery.h"

namespace DisplayOverlay {

namespace {

struct Glyph {
  char ch;
  uint8_t cols[5];
};

// Ported verbatim from generic/display_overlay.py's FONT dict (5x7 column-
// major glyphs). Lookup is a linear scan over this table -- small enough
// (46 entries) that this is simpler and just as fast as a dict on-device.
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
constexpr size_t kFontCount = sizeof(kFont) / sizeof(kFont[0]);

const uint8_t* glyphFor(char c) {
  char up = toupper((unsigned char)c);
  for (size_t i = 0; i < kFontCount; ++i) {
    if (kFont[i].ch == up) return kFont[i].cols;
  }
  for (size_t i = 0; i < kFontCount; ++i) {
    if (kFont[i].ch == ' ') return kFont[i].cols;
  }
  return nullptr;  // unreachable: space is always in the table
}

constexpr int kCharW = 5;
constexpr int kSpacing = 1;
constexpr int kGlyphStride = kCharW + kSpacing;
constexpr int kBatSqSize = 6;
constexpr int kBatSqX = kWidth - kBatSqSize - 4;   // 790
constexpr int kBatSqY = kHeight - kBatSqSize - 4;  // 470
constexpr int kBannerH = 14;
constexpr int kBannerY = kHeight - kBannerH;

void setPixel(uint8_t* buf, int x, int y, int color, int width = kWidth) {
  if (x < 0 || x >= width || y < 0 || y >= kHeight) return;
  int idx = (y * width + x) / 2;
  uint8_t b = buf[idx];
  if (x % 2 == 0) {
    buf[idx] = (b & 0x0F) | (uint8_t)(color << 4);
  } else {
    buf[idx] = (b & 0xF0) | (uint8_t)color;
  }
}

void setPixelPortrait(uint8_t* buf, int vx, int vy, int color, int width = kWidth) {
  setPixel(buf, width - 1 - vy, vx, color, width);
}

void renderTextLine(uint8_t* buf, const String& text, int y, int scale, int color, int width) {
  int totalW = text.length() * kGlyphStride * scale;
  int xOff = max(0, (width - totalW) / 2);
  for (size_t i = 0; i < text.length(); ++i) {
    const uint8_t* glyph = glyphFor(text[i]);
    for (int ci = 0; ci < 5; ++ci) {
      uint8_t colVal = glyph[ci];
      for (int ri = 0; ri < 7; ++ri) {
        if (colVal & (1 << ri)) {
          for (int sx = 0; sx < scale; ++sx) {
            for (int sy = 0; sy < scale; ++sy) {
              setPixel(buf, xOff + ci * scale + sx, y + ri * scale + sy, color, width);
            }
          }
        }
      }
    }
    xOff += kGlyphStride * scale;
  }
}

void renderOutlinedTextLineAt(uint8_t* buf, const String& text, int xStart, int y, int scale,
                               int width) {
  // Pass 1: white outline in the 8 neighbors of every lit pixel.
  int xOff = xStart;
  for (size_t i = 0; i < text.length(); ++i) {
    const uint8_t* glyph = glyphFor(text[i]);
    for (int ci = 0; ci < 5; ++ci) {
      uint8_t colVal = glyph[ci];
      for (int ri = 0; ri < 7; ++ri) {
        if (colVal & (1 << ri)) {
          for (int ox = -1; ox <= 1; ++ox) {
            for (int oy = -1; oy <= 1; ++oy) {
              if (ox == 0 && oy == 0) continue;
              for (int sx = 0; sx < scale; ++sx) {
                for (int sy = 0; sy < scale; ++sy) {
                  setPixel(buf, xOff + ci * scale + sx + ox, y + ri * scale + sy + oy,
                           kColWhite, width);
                }
              }
            }
          }
        }
      }
    }
    xOff += kGlyphStride * scale;
  }
  // Pass 2: black body.
  xOff = xStart;
  for (size_t i = 0; i < text.length(); ++i) {
    const uint8_t* glyph = glyphFor(text[i]);
    for (int ci = 0; ci < 5; ++ci) {
      uint8_t colVal = glyph[ci];
      for (int ri = 0; ri < 7; ++ri) {
        if (colVal & (1 << ri)) {
          for (int sx = 0; sx < scale; ++sx) {
            for (int sy = 0; sy < scale; ++sy) {
              setPixel(buf, xOff + ci * scale + sx, y + ri * scale + sy, kColBlack, width);
            }
          }
        }
      }
    }
    xOff += kGlyphStride * scale;
  }
}

void apply_critical_battery_banner(uint8_t* buf) {
  for (int y = kBannerY; y < kHeight; ++y) {
    for (int x = 0; x < kWidth; ++x) {
      setPixel(buf, x, y, kColRed);
    }
  }
  static const char* kMsg = "LOW POWER: REFRESH DISABLED. MANUALLY SKIP IMAGES OR PLUG IN.";
  renderTextLine(buf, kMsg, kBannerY + (kBannerH - 7) / 2, 1, kColWhite, kWidth);
}

// Ported from _wrap_text(): greedy word-wrap at max_chars per line.
void wrapText(const String& text, int maxChars, String out[], int& outCount, int maxLines) {
  outCount = 0;
  String currLine;
  int currLen = 0;
  int start = 0;
  int n = text.length();
  while (start <= n) {
    int sp = text.indexOf(' ', start);
    String word = (sp < 0) ? text.substring(start) : text.substring(start, sp);
    if (word.length() > 0) {
      int addLen = word.length() + (currLine.length() > 0 ? 1 : 0);
      if (currLen + addLen > maxChars && currLine.length() > 0) {
        if (outCount < maxLines) out[outCount] = currLine;
        outCount++;
        currLine = word;
        currLen = word.length();
      } else {
        if (currLine.length() > 0) currLine += ' ';
        currLine += word;
        currLen += addLen;
      }
    }
    if (sp < 0) break;
    start = sp + 1;
  }
  if (currLine.length() > 0) {
    if (outCount < maxLines) out[outCount] = currLine;
    outCount++;
  }
  if (outCount > maxLines) outCount = maxLines;
}

}  // namespace

bool applyBatterySquare(uint8_t* buf, int batteryPct) {
  if (batteryPct < 0) batteryPct = 100;  // mirrors `battery_pct is None` -> 100
  if (batteryPct < XiaoCommon::Battery::kCriticalBatteryPct) {
    apply_critical_battery_banner(buf);
    return false;
  }
  int color;
  if (batteryPct >= XiaoCommon::Battery::kHighPct) {
    color = kColGreen;
  } else if (batteryPct >= XiaoCommon::Battery::kMidPct) {
    color = kColYellow;
  } else {
    color = kColRed;
  }
  for (int dy = 0; dy < kBatSqSize; ++dy) {
    for (int dx = 0; dx < kBatSqSize; ++dx) {
      setPixel(buf, kBatSqX + dx, kBatSqY + dy, color);
    }
  }
  return true;
}

void applyCaptionOverlay(uint8_t* buf, const String& filename, const String& mode,
                          const String& description, bool isPortrait,
                          bool shiftForCriticalBattery) {
  if (mode.length() == 0 || mode == "none") return;

  int shift = shiftForCriticalBattery ? kBannerH : 0;

  // Derive title from the basename, stripping known suffixes -- mirrors
  // apply_caption_overlay()'s suffix list exactly (order matters: longer
  // "_l_u"/"_l_f"/"_p_u"/"_p_f" suffixes before the bare "_l"/"_p").
  int slash = filename.lastIndexOf('/');
  String base = (slash >= 0) ? filename.substring(slash + 1) : filename;
  if (base.endsWith(".bin")) base = base.substring(0, base.length() - 4);
  static const char* kSuffixes[] = {"_l_u", "_l_f", "_p_u", "_p_f", "_l", "_p"};
  for (const char* suf : kSuffixes) {
    size_t sufLen = strlen(suf);
    if (base.length() >= sufLen && base.endsWith(suf)) {
      base = base.substring(0, base.length() - sufLen);
      break;
    }
  }
  base.replace('_', ' ');
  String title = base;
  title.toUpperCase();
  title.trim();

  if (mode == "title") {
    renderOutlinedTextLineAt(buf, title,
                              max(0, (kWidth - (int)title.length() * kGlyphStride) / 2),
                              480 - 18 - shift, 1, kWidth);
    return;
  }

  String desc = description;
  desc.toUpperCase();
  desc.trim();

  if (mode == "details") {
    if (desc.length() == 0) {
      renderOutlinedTextLineAt(buf, title,
                                max(0, (kWidth - (int)title.length() * kGlyphStride) / 2),
                                480 - 18 - shift, 1, kWidth);
      return;
    }
    if (!isPortrait) {
      renderOutlinedTextLineAt(buf, desc,
                                max(0, (kWidth - (int)desc.length() * kGlyphStride) / 2),
                                480 - 18 - shift, 1, kWidth);
    } else {
      String lines[3];
      int count = 0;
      wrapText(desc, 76, lines, count, 3);
      if (count == 1) {
        renderOutlinedTextLineAt(buf, lines[0],
                                  max(0, (kWidth - (int)lines[0].length() * kGlyphStride) / 2),
                                  480 - 18 - shift, 1, kWidth);
      } else {
        for (int i = 0; i < count; ++i) {
          int y = 480 - 12 - shift - (count - 1 - i) * 10;
          renderOutlinedTextLineAt(
              buf, lines[i], max(0, (kWidth - (int)lines[i].length() * kGlyphStride) / 2), y,
              1, kWidth);
        }
      }
    }
    return;
  }

  if (mode == "title_details") {
    if (desc.length() == 0) {
      renderOutlinedTextLineAt(buf, title,
                                max(0, (kWidth - (int)title.length() * kGlyphStride) / 2),
                                480 - 18 - shift, 1, kWidth);
      return;
    }
    if (!isPortrait) {
      renderOutlinedTextLineAt(buf, desc,
                                max(0, (kWidth - (int)desc.length() * kGlyphStride) / 2),
                                480 - 12 - shift, 1, kWidth);
      renderOutlinedTextLineAt(buf, title,
                                max(0, (kWidth - (int)title.length() * kGlyphStride) / 2),
                                480 - 22 - shift, 1, kWidth);
    } else {
      String lines[3];
      int count = 0;
      wrapText(desc, 76, lines, count, 3);
      for (int i = 0; i < count; ++i) {
        int y = 480 - 12 - shift - (count - 1 - i) * 10;
        renderOutlinedTextLineAt(buf, lines[i],
                                  max(0, (kWidth - (int)lines[i].length() * kGlyphStride) / 2), y,
                                  1, kWidth);
      }
      int titleY = 480 - 12 - shift - count * 10;
      renderOutlinedTextLineAt(buf, title,
                                max(0, (kWidth - (int)title.length() * kGlyphStride) / 2),
                                titleY, 1, kWidth);
    }
  }
}

void applyStatusOverlay(uint8_t* buf, const String& text) {
  if (text.length() == 0) return;
  String t = text.substring(0, min((size_t)78, text.length()));
  t.toUpperCase();
  renderOutlinedTextLineAt(buf, t, 4, 8, 1, kWidth);
}

void applyDebugOverlay(uint8_t* buf, const String* lines, size_t count) {
  constexpr int kLineHeight = 9;
  constexpr int kMarginRight = 4;
  constexpr int kMarginTop = 4;
  int y = kMarginTop;
  for (size_t i = 0; i < count; ++i) {
    if (lines[i].length() == 0) continue;
    int w = lines[i].length() * kGlyphStride;
    int x = kWidth - kMarginRight - w;
    renderOutlinedTextLineAt(buf, lines[i], x, y, 1, kWidth);
    y += kLineHeight;
  }
}

void renderOutlinedTextLine(uint8_t* buf, const String& text, int y, int scale) {
  int totalW = text.length() * kGlyphStride * scale;
  int xStart = max(0, (kWidth - totalW) / 2);
  renderOutlinedTextLineAt(buf, text, xStart, y, scale, kWidth);
}

void renderOutlinedTextLinePortrait(uint8_t* buf, const String& text, int vy, int scale) {
  int totalW = text.length() * kGlyphStride * scale;
  int vxStart = max(0, (480 - totalW) / 2);
  // Two-pass outline-then-body, matching _render_outlined_text_line_portrait.
  struct Offset { int ox, oy; };
  Offset outline[8];
  int oc = 0;
  for (int ox = -1; ox <= 1; ++ox)
    for (int oy = -1; oy <= 1; ++oy)
      if (ox || oy) outline[oc++] = {ox, oy};

  for (int pass = 0; pass < 2; ++pass) {
    int color = (pass == 0) ? kColWhite : kColBlack;
    int vxOff = vxStart;
    for (size_t i = 0; i < text.length(); ++i) {
      const uint8_t* glyph = glyphFor(text[i]);
      for (int ci = 0; ci < 5; ++ci) {
        uint8_t colVal = glyph[ci];
        for (int ri = 0; ri < 7; ++ri) {
          if (colVal & (1 << ri)) {
            if (pass == 0) {
              for (int k = 0; k < oc; ++k) {
                for (int sx = 0; sx < scale; ++sx) {
                  for (int sy = 0; sy < scale; ++sy) {
                    setPixelPortrait(buf, vxOff + ci * scale + sx + outline[k].ox,
                                      vy + ri * scale + sy + outline[k].oy, color, kWidth);
                  }
                }
              }
            } else {
              for (int sx = 0; sx < scale; ++sx) {
                for (int sy = 0; sy < scale; ++sy) {
                  setPixelPortrait(buf, vxOff + ci * scale + sx, vy + ri * scale + sy, color,
                                    kWidth);
                }
              }
            }
          }
        }
      }
      vxOff += kGlyphStride * scale;
    }
  }
}

}  // namespace DisplayOverlay
