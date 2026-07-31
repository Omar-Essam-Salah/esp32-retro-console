#include "sdcard.h"

#include <SD.h>
#include <SPI.h>

#include "../config/pins.h"

namespace sdcard {

static SPIClass sdSpi(HSPI);
static bool mounted = false;

bool init() {
    // Warm-reboot recovery: after a crash/soft-reset the card can be stuck
    // mid-transaction and will refuse CMD0, which shows up as "no SD card"
    // until a second reset happens to catch it idle. The SD spec says a card
    // returns to idle after >=74 clocks with CS and MOSI held high, so pulse
    // ~100 of them by hand before handing the bus to the SD driver.
    pinMode(PIN_SD_SS, OUTPUT);
    digitalWrite(PIN_SD_SS, HIGH);
    pinMode(PIN_SD_MOSI, OUTPUT);
    digitalWrite(PIN_SD_MOSI, HIGH);
    pinMode(PIN_SD_SCK, OUTPUT);
    digitalWrite(PIN_SD_SCK, LOW);
    for (int i = 0; i < 100; i++) {
        digitalWrite(PIN_SD_SCK, HIGH);
        delayMicroseconds(2);
        digitalWrite(PIN_SD_SCK, LOW);
        delayMicroseconds(2);
    }

    sdSpi.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_SS);
    // Prefer a FAST mount (directory reads of big libraries are much quicker
    // at 40MHz). Retry the fast speeds a few times before falling back, so a
    // slightly marginal card still lands on a high clock instead of 400kHz.
    static const uint32_t kSpeeds[] = {40000000, 25000000, 10000000, 4000000,
                                       400000};
    for (int attempt = 0; attempt < 3 && !mounted; attempt++) {
        for (uint32_t speed : kSpeeds) {
            mounted = SD.begin(PIN_SD_SS, sdSpi, speed);
            if (mounted) {
                Serial.printf("SD mounted at %u Hz\n", speed);
                return true;
            }
            SD.end();
        }
        delay(120);  // let a freshly-inserted card settle, then retry
    }
    return mounted;
}

bool isMounted() { return mounted; }

size_t listFiles(const char *dirPath, const char *extension,
                 String *names, size_t maxCount) {
    if (!mounted) return 0;

    File dir = SD.open(dirPath);
    if (!dir || !dir.isDirectory()) return 0;

    size_t count = 0;
    File entry;
    while (count < maxCount && (entry = dir.openNextFile())) {
        if (!entry.isDirectory()) {
            String name = entry.name();
            String lower = name;
            lower.toLowerCase();
            if (lower.endsWith(extension)) {
                names[count++] = name;
            }
        }
        entry.close();
    }
    dir.close();
    return count;
}

}  // namespace sdcard
