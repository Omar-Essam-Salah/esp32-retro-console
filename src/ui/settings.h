#pragma once

#include <Arduino.h>

// Device settings screen: WiFi upload, LED effects, volume, about.

namespace settings {

// Load persisted prefs from NVS and apply them (volume, aspect, LED).
// Call once in setup().
void load();

void enter();

// One tick. Returns true when the user leaves settings (back to main menu).
bool update();

// Ambient LED effects on/off (read by main loop)
bool ledEnabled();

}  // namespace settings
