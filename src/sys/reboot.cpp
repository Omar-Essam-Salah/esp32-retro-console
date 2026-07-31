#include "reboot.h"

#include <Arduino.h>
#include <esp_system.h>

namespace reboot {

// Persists across a soft reset (undefined after a real power-on).
RTC_NOINIT_ATTR static uint32_t s_flag;
static const uint32_t MAGIC_SKIP = 0x5A1D0001u;

void toMenu() {
    s_flag = MAGIC_SKIP;
    esp_restart();
}

void hard() {
    s_flag = 0;
    esp_restart();
}

bool consumeSkipIntro() {
    // Only trust the flag on a software restart; on a cold power-on the RTC
    // value is garbage.
    esp_reset_reason_t rr = esp_reset_reason();
    bool skip = (rr == ESP_RST_SW) && (s_flag == MAGIC_SKIP);
    s_flag = 0;
    return skip;
}

}  // namespace reboot
