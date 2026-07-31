#include "display.h"

#include "../config/pins.h"

// UGE 2.8" 320x240 SPI panel (ILI9341 or ST7789), write-only (no MISO).
// Runs on the FSPI host; the SD card uses HSPI, so there is no bus conflict.

namespace display {

Arduino_GFX *gfx = nullptr;
static Arduino_DataBus *bus = nullptr;

static uint8_t s_brightness = 255;
#ifdef PIN_TFT_BL
static const int kBlChannel = 7;  // LEDC channel for the backlight
#endif

void setBrightness(uint8_t level) {
    s_brightness = level;
#ifdef PIN_TFT_BL
    ledcWrite(kBlChannel, level);
#endif
    // Without a BL pin this module's backlight is fixed, so brightness is
    // applied in software by dimColor() (used when the emulators build their
    // colour tables). Pure black can't get darker (backlight stays on), but
    // everything brighter than black scales down.
}

uint8_t getBrightness() { return s_brightness; }

uint16_t dimColor(uint16_t c) {
    if (s_brightness >= 255) return c;
    uint32_t r = ((c >> 11) & 0x1F) * s_brightness / 255;
    uint32_t g = ((c >> 5) & 0x3F) * s_brightness / 255;
    uint32_t b = (c & 0x1F) * s_brightness / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

bool init() {
    bus = new Arduino_ESP32SPI(PIN_TFT_DC, PIN_TFT_CS, PIN_TFT_SCK,
                               PIN_TFT_MOSI, GFX_NOT_DEFINED /* MISO */);

#if defined(DISPLAY_DRIVER_ST7789)
    // rotation 1 = landscape 320x240; panel is non-IPS (no colour inversion)
    gfx = new Arduino_ST7789(bus, PIN_TFT_RST, 1 /* rotation */,
                             false /* IPS */, 240, 320);
#else  // default: ILI9341
    gfx = new Arduino_ILI9341(bus, PIN_TFT_RST, 1 /* rotation */,
                              false /* IPS */);
#endif

    // 80MHz SPI for a fast full-screen blit (emulator frames). If the panel
    // shows noise/garbage on longer wiring, drop this back to 40000000.
    if (!gfx->begin(80000000)) {
        return false;
    }

    // This panel mirrors the image under the library's stock landscape
    // rotations, so text comes out right-to-left. Override MADCTL (reg 0x36)
    // directly to get an un-mirrored, upright landscape.
    //   MV=0x20 landscape (swap axes), MX=0x40 flip X, MY=0x80 flip Y,
    //   BGR=0x08 colour order.
    // MV|MX = un-mirrored landscape. If it's upright but the text reads
    // upside-down, swap MX -> MY (i.e. use 0x20|0x80).
    // Colour order: this panel actually wants RGB (not the ILI9341 default
    // BGR) — with BGR set, standard RGB565 came out red/blue swapped (yellow
    // showed as cyan). If colours ever look swapped again, toggle the 0x08 bit.
#if defined(DISPLAY_DRIVER_ST7789)
    const uint8_t madctl = 0x20 | 0x40 | 0x08;  // MV | MX | BGR
#else
    const uint8_t madctl = 0x20 | 0x40;         // MV | MX  (RGB)
#endif
    bus->beginWrite();
    bus->writeC8D8(0x36, madctl);
    bus->endWrite();

#ifdef PIN_TFT_BL
    // PWM the backlight so the brightness setting can dim it.
    ledcSetup(kBlChannel, 20000 /* 20kHz, no audible whine */, 8 /* 8-bit */);
    ledcAttachPin(PIN_TFT_BL, kBlChannel);
    ledcWrite(kBlChannel, s_brightness);
#endif

    gfx->fillScreen(BLACK);
    return true;
}

void pushFrame(const uint16_t *frame) {
    gfx->draw16bitRGBBitmap(0, 0, const_cast<uint16_t *>(frame), SCREEN_WIDTH,
                            SCREEN_HEIGHT);
}

void statusLine(const char *msg, uint16_t color) {
    gfx->fillRect(0, SCREEN_HEIGHT - 16, SCREEN_WIDTH, 16, BLACK);
    gfx->setTextColor(color);
    gfx->setTextSize(1);
    gfx->setCursor(4, SCREEN_HEIGHT - 12);
    gfx->print(msg);
}

}  // namespace display

// C-callable shim so the nofrendo OSD (C) can dim its palette too.
extern "C" uint16_t display_dim565(uint16_t c) {
    return display::dimColor(c);
}
