#include "zip_extractor.h"

#include <LittleFS.h>
#include <rom/miniz.h>

namespace XiaoCommon {
namespace ZipExtractor {

namespace {

uint32_t readU32(File& f) {
  uint8_t b[4];
  f.read(b, 4);
  return (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) |
         ((uint32_t)b[3] << 24);
}

uint16_t readU16(File& f) {
  uint8_t b[2];
  f.read(b, 2);
  return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}

void ensureDirsFor(const String& path) {
  // Mirrors extract_zip()'s incremental os.mkdir() over each path segment.
  int idx = 0;
  while (true) {
    int slash = path.indexOf('/', idx + 1);
    if (slash < 0) break;
    String dir = path.substring(0, slash);
    if (dir.length() > 0 && !LittleFS.exists(dir)) {
      LittleFS.mkdir(dir);
    }
    idx = slash;
  }
}

}  // namespace

bool extract(const char* zipPath, const char* destDir) {
  File f = LittleFS.open(zipPath, "r");
  if (!f) {
    Serial.printf("ZipExtractor: failed to open %s\n", zipPath);
    return false;
  }
  Serial.printf("Opening ZIP file: %s\n", zipPath);

  String dest(destDir);

  while (true) {
    uint8_t sig[4];
    size_t n = f.read(sig, 4);
    if (n < 4) break;
    if (!(sig[0] == 'P' && sig[1] == 'K' && sig[2] == 0x03 && sig[3] == 0x04)) {
      // Reached the central directory / end of local file entries.
      break;
    }

    f.seek(f.position() + 4);  // skip version + flags
    uint16_t compMethod = readU16(f);
    f.seek(f.position() + 8);  // skip mod time/date + CRC-32
    uint32_t compSize = readU32(f);
    uint32_t uncompSize = readU32(f);
    uint16_t filenameLen = readU16(f);
    uint16_t extraLen = readU16(f);

    char nameBuf[256];
    uint16_t nameReadLen = filenameLen < sizeof(nameBuf) - 1 ? filenameLen : sizeof(nameBuf) - 1;
    f.read((uint8_t*)nameBuf, nameReadLen);
    if (filenameLen > nameReadLen) f.seek(f.position() + (filenameLen - nameReadLen));
    nameBuf[nameReadLen] = '\0';
    String filename(nameBuf);

    if (extraLen > 0) f.seek(f.position() + extraLen);

    String outPath = dest + "/" + filename;

    // Read the compressed (or stored) payload into a heap buffer.
    uint8_t* compBuf = nullptr;
    if (compSize > 0) {
      compBuf = (uint8_t*)malloc(compSize);
      if (!compBuf) {
        Serial.println("ZipExtractor: OOM reading entry payload");
        f.close();
        return false;
      }
      f.read(compBuf, compSize);
    }

    ensureDirsFor(outPath);

    bool isDir = filename.endsWith("/");
    if (!isDir) {
      if (compMethod == 0) {  // Stored
        File out = LittleFS.open(outPath, "w");
        if (out) {
          if (compBuf && compSize > 0) out.write(compBuf, compSize);
          out.close();
          Serial.printf("Extracted: %s\n", filename.c_str());
        } else {
          Serial.printf("ZipExtractor: failed to open %s for write\n", outPath.c_str());
        }
      } else if (compMethod == 8) {  // Deflated -- raw deflate stream, no zlib header
        uint8_t* outBuf = (uint8_t*)malloc(uncompSize > 0 ? uncompSize : 1);
        if (!outBuf) {
          Serial.println("ZipExtractor: OOM allocating decompress buffer");
        } else {
          size_t actualOut = tinfl_decompress_mem_to_mem(
              outBuf, uncompSize, compBuf, compSize, 0 /* raw deflate, no zlib header */);
          if (actualOut == TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
            Serial.printf("ZipExtractor: inflate failed for %s\n", filename.c_str());
          } else {
            File out = LittleFS.open(outPath, "w");
            if (out) {
              out.write(outBuf, actualOut);
              out.close();
              Serial.printf("Extracted: %s\n", filename.c_str());
            } else {
              Serial.printf("ZipExtractor: failed to open %s for write\n", outPath.c_str());
            }
          }
          free(outBuf);
        }
      } else {
        Serial.printf("Warning: Unsupported compression method: %u\n", compMethod);
      }
    }

    if (compBuf) free(compBuf);
  }

  f.close();
  Serial.println("ZIP extraction complete.");
  return true;
}

}  // namespace ZipExtractor
}  // namespace XiaoCommon
