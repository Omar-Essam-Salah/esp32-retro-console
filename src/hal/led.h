#pragma once

#include <Arduino.h>

// Onboard WS2812 RGB LED (GPIO48) driven via the Arduino neopixelWrite()
// RMT helper. Used for ambient state feedback and button/activity blips.

namespace led {

void init();

// Solid color (0-255 each). Values are gamma-scaled down a bit so the very
// bright onboard LED isn't blinding.
void set(uint8_t r, uint8_t g, uint8_t b);
void off();

// One-shot colored flash for ~ms, then restore the previous ambient color.
void blip(uint8_t r, uint8_t g, uint8_t b, uint16_t ms);

// Smooth "breathing" ambient color — call every frame with millis().
void breathe(uint8_t r, uint8_t g, uint8_t b, uint32_t nowMs);

}  // namespace led
