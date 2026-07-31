#pragma once

// ---------------------------------------------------------------------------
// Pin mapping — single source of truth
// Board: ESP32-S3 (octal PSRAM: GPIO 35/36/37 unusable, 26-34 flash/psram)
// ---------------------------------------------------------------------------

// -------- Display: UGE 2.8" 320x240 SPI (ILI9341 or ST7789) ----------------
#define DISPLAY_DRIVER_ILI9341
// #define DISPLAY_DRIVER_ST7789

// Module pins: GND, 3V3, CS, RST, SCK, MOSI, D/C  (no MISO = write-only)
#define PIN_TFT_CS    10
#define PIN_TFT_RST   9
#define PIN_TFT_SCK   12
#define PIN_TFT_MOSI  11
#define PIN_TFT_DC    8

// #define PIN_TFT_BL 14

// -------- SD card (HW-125 module, its own SPI bus) --------------------------
#define PIN_SD_SS     4   // CS
#define PIN_SD_SCK    5
#define PIN_SD_MOSI   6   // DI
#define PIN_SD_MISO   7   // DO

// -------- MAX98357A I2S audio (سيب السماعة مفصولة مؤقتاً) -------------------
#define PIN_I2S_BCLK  17
#define PIN_I2S_LRC   18
#define PIN_I2S_DIN   21

// -------- Joystick Shield V1.A Input (Yellow Header Wiring) ----------------
#define INPUT_ANALOG_JOYSTICK
#define PIN_JOY_VRX   1   // Analog X
#define PIN_JOY_VRY   2   // Analog Y

// Discrete Digital Buttons from Yellow Header
#define PIN_BTN_A     13  // Up
#define PIN_BTN_B     14  // Right
#define PIN_BTN_C     15  // Down
#define PIN_BTN_D     16  // Left
#define PIN_BTN_E     38  // Pause / Menu
#define PIN_BTN_F     39  // Back
#define PIN_BTN_K     40  // Joystick Button (Click - Action A override)

// -------- Onboard WS2812 RGB LED (ESP32-S3-DevKitC-1) -----------------------
#define PIN_RGB_LED   48

// Display geometry (landscape)
#define SCREEN_WIDTH  320
#define SCREEN_HEIGHT 240