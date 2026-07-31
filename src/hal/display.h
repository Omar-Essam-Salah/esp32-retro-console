#pragma once

#include <Arduino_GFX_Library.h>

// ST7789V over 8-bit parallel (I8080), driven by the ESP32-S3 LCD_CAM
// peripheral through Arduino_GFX. Runs on core 1 together with the game loop.

namespace display {

// Global GFX handle, valid after init()
extern Arduino_GFX *gfx;

// Initialize bus + panel. Returns false if the panel did not respond.
bool init();

// Push a full 320x240 RGB565 frame (used by the emulator video-out)
void pushFrame(const uint16_t *frame);

// Convenience helpers for UI text
void statusLine(const char *msg, uint16_t color);

// Backlight brightness 0-255 (PWM). No-op unless PIN_TFT_BL is wired.
void setBrightness(uint8_t level);
uint8_t getBrightness();

// Scale an RGB565 colour by the current brightness (software dimming, used by
// the emulators when they build their colour tables). Returns c unchanged at
// full brightness.
uint16_t dimColor(uint16_t c);

}  // namespace display
