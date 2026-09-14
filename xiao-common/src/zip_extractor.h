#pragma once
// ==========================================================================
// ZipExtractor -- Arduino/C++ port of generic/unzip.py's extract_zip().
//
// Walks local-file-header entries of a ZIP stored on LittleFS (as
// generic/unzip.py does) and writes each to `destDir`. The server
// (picframes-server/image/zip.py) builds daily.zip with
// zipfile.ZIP_DEFLATED, so both STORED (method 0) and DEFLATED (method 8)
// must be supported -- unlike MicroPython's `deflate` module, this uses
// the ESP32/S3 ROM's tinfl (miniz) raw-inflate routine, which is linked
// automatically via the ROM .ld script (no extra library needed).
// ==========================================================================

#include <Arduino.h>

namespace XiaoCommon {
namespace ZipExtractor {

// Extracts every file entry in `zipPath` into `destDir` (creating
// subdirectories as needed), matching extract_zip()'s behavior. Returns
// true if the whole archive was walked without a hard I/O error (an
// individual unsupported-compression-method entry is skipped with a
// logged warning, mirroring the Python's `continue`, and does not fail
// the whole extraction).
bool extract(const char* zipPath, const char* destDir);

}  // namespace ZipExtractor
}  // namespace XiaoCommon
