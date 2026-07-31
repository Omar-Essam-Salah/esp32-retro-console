#pragma once

#include <Arduino.h>

// SD card on the TFT shield's onboard slot, SPI mode on a dedicated bus
// (the LCD runs on the parallel I8080 bus, so there is no contention).

namespace sdcard {

bool init();
bool isMounted();

// Lists files with a matching extension (e.g. ".nes") in a directory.
// Fills `names` with up to `maxCount` filenames; returns the count.
size_t listFiles(const char *dirPath, const char *extension,
                 String *names, size_t maxCount);

}  // namespace sdcard
