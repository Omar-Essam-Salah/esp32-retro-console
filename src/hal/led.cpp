#include "led.h"

#include "../config/pins.h"

namespace led {

static uint8_t curR = 0, curG = 0, curB = 0;
static const uint8_t kMaxBright = 60;  // cap the very bright onboard LED

static uint8_t scale(uint8_t v) { return (uint16_t)v * kMaxBright / 255; }

void init() {
    // neopixelWrite is provided by esp32-hal-rgb-led (arduino-esp32)
    set(0, 0, 0);
}

void set(uint8_t r, uint8_t g, uint8_t b) {
    curR = r;
    curG = g;
    curB = b;
    neopixelWrite(PIN_RGB_LED, scale(r), scale(g), scale(b));
}

void off() { set(0, 0, 0); }

void blip(uint8_t r, uint8_t g, uint8_t b, uint16_t ms) {
    uint8_t pr = curR, pg = curG, pb = curB;
    neopixelWrite(PIN_RGB_LED, scale(r), scale(g), scale(b));
    delay(ms);
    set(pr, pg, pb);
}

void breathe(uint8_t r, uint8_t g, uint8_t b, uint32_t nowMs) {
    // triangle wave 0..255..0 over ~3s
    uint32_t phase = nowMs % 3000;
    uint32_t lvl = phase < 1500 ? phase : (3000 - phase);  // 0..1500
    uint8_t k = (uint8_t)(lvl * 255 / 1500);
    neopixelWrite(PIN_RGB_LED, scale((uint16_t)r * k / 255),
                  scale((uint16_t)g * k / 255), scale((uint16_t)b * k / 255));
}

}  // namespace led
