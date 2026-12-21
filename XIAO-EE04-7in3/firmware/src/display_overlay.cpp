#include "display_overlay.h"

#include <LittleFS.h>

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
    {'%', {0x23, 0x13, 0x08, 0x64, 0x62}},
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

namespace {

inline void putPx(uint8_t* buf, int vx, int vy, int color, bool isPortrait) {
  if (isPortrait) {
    if (vx < 0 || vx >= kHeight || vy < 0 || vy >= kWidth) return;
    setPixelPortrait(buf, vx, vy, color, kWidth);
  } else {
    setPixel(buf, vx, vy, color, kWidth);
  }
}

void fillRectV(uint8_t* buf, int x, int y, int w, int h, int color, bool isPortrait) {
  for (int dy = 0; dy < h; ++dy) {
    for (int dx = 0; dx < w; ++dx) {
      putPx(buf, x + dx, y + dy, color, isPortrait);
    }
  }
}

void drawRectV(uint8_t* buf, int x, int y, int w, int h, int color, int thickness,
               bool isPortrait) {
  fillRectV(buf, x, y, w, thickness, color, isPortrait);
  fillRectV(buf, x, y + h - thickness, w, thickness, color, isPortrait);
  fillRectV(buf, x, y, thickness, h, color, isPortrait);
  fillRectV(buf, x + w - thickness, y, thickness, h, color, isPortrait);
}

void drawTextV(uint8_t* buf, const String& text, int x, int y, int scale, int color,
               bool isPortrait) {
  int xOff = x;
  for (size_t i = 0; i < text.length(); ++i) {
    const uint8_t* glyph = glyphFor(text[i]);
    for (int ci = 0; ci < 5; ++ci) {
      uint8_t colVal = glyph[ci];
      for (int ri = 0; ri < 7; ++ri) {
        if (colVal & (1 << ri)) {
          for (int sx = 0; sx < scale; ++sx) {
            for (int sy = 0; sy < scale; ++sy) {
              putPx(buf, xOff + ci * scale + sx, y + ri * scale + sy, color, isPortrait);
            }
          }
        }
      }
    }
    xOff += kGlyphStride * scale;
  }
}

String truncateStr(const String& s, size_t maxLen) {
  if (s.length() <= maxLen) return s;
  if (maxLen <= 2) return s.substring(0, maxLen);
  return s.substring(0, maxLen - 2) + "..";
}

void blitBinThumbnail(uint8_t* buf, const String& path, int dstX, int dstY, int tw, int th,
                      bool isPortrait) {
  File f = LittleFS.open(path, "r");
  if (!f) {
    fillRectV(buf, dstX, dstY, tw, th, kColWhite, isPortrait);
    String miss = "MISSING";
    int tx = dstX + max(0, (tw - (int)miss.length() * kGlyphStride) / 2);
    int ty = dstY + max(0, (th - 7) / 2);
    drawTextV(buf, miss, tx, ty, 1, kColBlack, isPortrait);
    return;
  }

  uint8_t rowBuf[400];  // 800 pixels @ 4bpp; zero heap allocation
  if (!isPortrait) {
    for (int dy = 0; dy < th; ++dy) {
      int srcY = (dy * kHeight) / th;
      f.seek((uint32_t)srcY * 400, SeekSet);
      if (f.read(rowBuf, 400) != 400) continue;
      for (int dx = 0; dx < tw; ++dx) {
        int srcX = (dx * kWidth) / tw;
        uint8_t byte = rowBuf[srcX >> 1];
        int col = ((srcX & 1) == 0) ? (byte >> 4) : (byte & 0x0F);
        putPx(buf, dstX + dx, dstY + dy, col, false);
      }
    }
  } else {
    // Portrait .bin is stored 270-deg rotated: virtual (srcVx, srcVy) lives
    // at physical py = srcVx, px = 799 - srcVy.
    for (int dx = 0; dx < tw; ++dx) {
      int srcVx = (dx * kHeight) / tw;
      f.seek((uint32_t)srcVx * 400, SeekSet);
      if (f.read(rowBuf, 400) != 400) continue;
      for (int dy = 0; dy < th; ++dy) {
        int srcVy = (dy * kWidth) / th;
        int px = (kWidth - 1) - srcVy;
        uint8_t byte = rowBuf[px >> 1];
        int col = ((px & 1) == 0) ? (byte >> 4) : (byte & 0x0F);
        putPx(buf, dstX + dx, dstY + dy, col, true);
      }
    }
  }
  f.close();
}

}  // namespace

void renderStatusScreen(uint8_t* buf, const StatusScreenInfo& info) {
  memset(buf, 0x11, (kWidth * kHeight) / 2);  // fill white

  bool isPortrait = info.orientation.indexOf("portrait") >= 0;
  int cw = isPortrait ? kHeight : kWidth;
  int ch = isPortrait ? kWidth : kHeight;

  // ---- Header bar ----
  fillRectV(buf, 0, 0, cw, 48, kColBlack, isPortrait);
  String nameStr = info.deviceName.length() > 0 ? info.deviceName : info.mac;
  nameStr.toUpperCase();
  drawTextV(buf, truncateStr(nameStr, isPortrait ? 18 : 34), 12, 17, 2, kColWhite, isPortrait);

  String batPillText;
  int pillBg = kColWhite;
  int pillFg = kColBlack;
  if (info.batteryPct >= 0) {
    batPillText = String(info.batteryPct) + "%";
    if (info.batteryPct >= XiaoCommon::Battery::kHighPct) {
      pillBg = kColGreen;
      pillFg = kColWhite;
    } else if (info.batteryPct >= XiaoCommon::Battery::kMidPct) {
      pillBg = kColYellow;
      pillFg = kColBlack;
    } else {
      pillBg = kColRed;
      pillFg = kColWhite;
    }
  } else {
    batPillText = "N/A";
  }
  int pillW = max(76, (int)batPillText.length() * kGlyphStride * 2 + 16);
  int pillX = cw - pillW - 12;
  fillRectV(buf, pillX, 8, pillW, 32, pillBg, isPortrait);
  int btx = pillX + (pillW - (int)batPillText.length() * kGlyphStride * 2) / 2;
  drawTextV(buf, batPillText, btx, 17, 2, pillFg, isPortrait);

  // ---- Metadata lines ----
  String owner = info.ownerUsername.length() > 0 ? info.ownerUsername : "UNKNOWN";
  owner.toUpperCase();
  String playlist = info.playlistName.length() > 0 ? info.playlistName : "DEFAULT";
  playlist.toUpperCase();
  String macUp = info.mac;
  macUp.toUpperCase();
  String fwUp = info.fwVersion;
  fwUp.toUpperCase();
  String ssidUp = info.ssid.length() > 0 ? info.ssid : "(NONE)";
  ssidUp.toUpperCase();
  String ipUp = info.lastIp.length() > 0 ? info.lastIp : "UNKNOWN";
  ipUp.toUpperCase();
  String serverUp = info.serverHost.length() > 0 ? info.serverHost : "NONE";
  serverUp.toUpperCase();
  String orientUp = info.orientation.length() > 0 ? info.orientation : "LANDSCAPE";
  orientUp.toUpperCase();
  String sleepStr = info.sleepInterval >= 60 ? (String(info.sleepInterval / 60) + "M")
                                              : (String(info.sleepInterval) + "S");
  String batDetail = info.batteryPct >= 0
                         ? (String(info.batteryPct) + "% (" + String(info.batteryVolts, 2) + "V)")
                         : "N/A";
  String pairedStr = info.paired ? "YES" : "NO";

  int dividerY;
  if (!isPortrait) {
    int x = 12, y = 56, step = 15;
    drawTextV(buf, truncateStr("USER: " + owner + "   PLAYLIST: " + playlist, 128), x, y, 1,
              kColBlack, false);
    y += step;
    drawTextV(buf, truncateStr("MAC: " + macUp + "   FW: V" + fwUp, 128), x, y, 1, kColBlack,
              false);
    y += step;
    drawTextV(buf, truncateStr("WIFI: " + ssidUp + "   IP: " + ipUp, 128), x, y, 1, kColBlack,
              false);
    y += step;
    drawTextV(buf, truncateStr("SERVER: " + serverUp + "   PAIRED: " + pairedStr, 128), x, y, 1,
              kColBlack, false);
    y += step;
    drawTextV(buf,
              truncateStr("BATTERY: " + batDetail + "   SLEEP: " + sleepStr +
                              "   ORIENT: " + orientUp,
                          128),
              x, y, 1, kColBlack, false);
    dividerY = 136;
  } else {
    int x = 10, y = 56, step = 18;
    drawTextV(buf, truncateStr("USER: " + owner + "   PLAYLIST: " + playlist, 76), x, y, 1,
              kColBlack, true);
    y += step;
    drawTextV(buf, truncateStr("MAC: " + macUp + "   FW: V" + fwUp, 76), x, y, 1, kColBlack, true);
    y += step;
    drawTextV(buf, truncateStr("WIFI: " + ssidUp + "   IP: " + ipUp, 76), x, y, 1, kColBlack, true);
    y += step;
    drawTextV(buf, truncateStr("SERVER: " + serverUp, 76), x, y, 1, kColBlack, true);
    y += step;
    drawTextV(buf, truncateStr("PAIRED: " + pairedStr + "   BAT: " + batDetail, 76), x, y, 1,
              kColBlack, true);
    y += step;
    drawTextV(buf, truncateStr("SLEEP: " + sleepStr + "   ORIENT: " + orientUp, 76), x, y, 1,
              kColBlack, true);
    dividerY = 172;
  }
  fillRectV(buf, 0, dividerY, cw, 1, kColBlack, isPortrait);

  // ---- Loaded images thumbnail grid ----
  int secHeaderY = dividerY + 10;
  String secTitle = "LOADED IMAGES (" + String(info.images.size()) + ")";
  if (!info.images.empty()) {
    secTitle += "  CURRENT: #" + String(info.currentIndex + 1);
  }
  drawTextV(buf, secTitle, isPortrait ? 10 : 12, secHeaderY, 1, kColBlack, isPortrait);

  int cols = isPortrait ? 3 : 5;
  int rows = isPortrait ? 3 : 2;
  int maxThumbs = cols * rows;
  int cellW = 150;
  int cellH = isPortrait ? 186 : 112;
  int thumbW = isPortrait ? 102 : 144;
  int thumbH = isPortrait ? 170 : 86;
  int x0 = isPortrait ? 9 : 12;
  int gapX = 6;
  int y0 = isPortrait ? 204 : 166;
  int gapY = isPortrait ? 6 : 12;

  if ((int)info.images.size() > maxThumbs) {
    String more = "+" + String((int)info.images.size() - maxThumbs) + " MORE";
    int mx = cw - (isPortrait ? 10 : 12) - (int)more.length() * kGlyphStride;
    drawTextV(buf, more, mx, secHeaderY, 1, kColRed, isPortrait);
  }

  if (info.images.empty()) {
    drawTextV(buf, "NO IMAGES LOADED IN /IMAGES/", x0, y0 + 24, 1, kColBlack, isPortrait);
  } else {
    int count = min((int)info.images.size(), maxThumbs);
    for (int i = 0; i < count; ++i) {
      int col = i % cols;
      int row = i / cols;
      int cx = x0 + col * (cellW + gapX);
      int cy = y0 + row * (cellH + gapY);
      int tx = cx + (cellW - thumbW) / 2;
      int ty = cy;

      blitBinThumbnail(buf, info.images[i].path, tx, ty, thumbW, thumbH, isPortrait);

      bool isCurrent = (i == info.currentIndex);
      drawRectV(buf, tx, ty, thumbW, thumbH, isCurrent ? kColGreen : kColBlack, isCurrent ? 2 : 1,
                isPortrait);

      String lbl = info.images[i].label;
      lbl.replace('_', ' ');
      lbl.toUpperCase();
      lbl = truncateStr(lbl, 22);
      int lx = cx + max(0, (cellW - (int)lbl.length() * kGlyphStride) / 2);
      drawTextV(buf, lbl, lx, ty + thumbH + 5, 1, isCurrent ? kColGreen : kColBlack, isPortrait);
    }
  }

  // ---- Footer legend ----
  int footerY = ch - (isPortrait ? 28 : 22);
  fillRectV(buf, 0, footerY, cw, 1, kColBlack, isPortrait);
  if (!isPortrait) {
    String leg = "KEY1: NEXT (HOLD: STATUS)  KEY2: ROTATE (HOLD: RESET)  KEY3 HOLD: WI-FI  RST: SYNC";
    int lx = max(4, (cw - (int)leg.length() * kGlyphStride) / 2);
    drawTextV(buf, leg, lx, footerY + 8, 1, kColBlack, false);
  } else {
    String leg1 = "KEY1: NEXT (HOLD: STATUS)  KEY2: ROTATE (HOLD: RESET)";
    String leg2 = "KEY3 HOLD: WI-FI   RST: SYNC";
    drawTextV(buf, leg1, max(4, (cw - (int)leg1.length() * kGlyphStride) / 2), footerY + 5, 1,
              kColBlack, true);
    drawTextV(buf, leg2, max(4, (cw - (int)leg2.length() * kGlyphStride) / 2), footerY + 16, 1,
              kColBlack, true);
  }
}

}  // namespace DisplayOverlay
