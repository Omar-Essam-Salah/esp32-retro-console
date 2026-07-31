#pragma once

#include <Arduino.h>

// WiFi ROM manager: brings up a WiFi access point and a small web server so
// you can upload .nes files to /roms (and delete them) from any phone/laptop.
// Kept OFF during gameplay — WiFi + tight NES timing don't mix.

namespace wifiupload {

// AP credentials (also shown on the settings screen)
static const char *kSsid = "RetroConsole";
static const char *kPass = "12345678";  // WPA2 needs >= 8 chars

bool isRunning();
String ipAddress();

// Start the AP + web server. Safe to call when already running.
void start();
// Stop the server and shut WiFi down (call before launching a game).
void stop();
// Pump the web server; call frequently while in the menu/settings.
void handle();

}  // namespace wifiupload
