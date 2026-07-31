// nofrendo video output -> our ST7789 via Arduino_GFX.
//  - Overscan crop: the NES renders a "dirty" ~8px column on each edge that
//    real TVs hid; we crop it so no stray line shows on the sides.
//  - Fullscreen: stretch the cropped 240px width to fill 320.
//  - Fit:        1:1 cropped (240px) centered.

extern "C" {
#include <nes/nes.h>
}

#include <Arduino_GFX_Library.h>

#include "../config/pins.h"
#include "../hal/display.h"

extern "C" uint16_t myPalette[256];

// crop 8px off each side -> 240 visible source columns
static const int kOverscan = 8;
static const int kSrcW = NES_SCREEN_WIDTH - 2 * kOverscan;  // 240

static bool fullscreen = true;
static int16_t fit_x, fit_y;
static uint16_t xmap[SCREEN_WIDTH];      // out x -> nes src x (stretch)
static uint16_t lineBuf[SCREEN_WIDTH];   // one stretched RGB565 scanline

static Arduino_TFT *tft() { return static_cast<Arduino_TFT *>(display::gfx); }

extern "C" void nes_video_set_fullscreen(int on) {
    fullscreen = on ? true : false;
    display::gfx->fillScreen(BLACK);
}

extern "C" void display_init() {
    int16_t w = display::gfx->width();
    int16_t h = display::gfx->height();
    fit_x = (w - kSrcW) / 2;
    if (fit_x < 0) fit_x = 0;
    fit_y = (h - NES_SCREEN_HEIGHT) / 2;
    if (fit_y < 0) fit_y = 0;
    for (int x = 0; x < w && x < SCREEN_WIDTH; x++) {
        xmap[x] = (uint16_t)(kOverscan + (uint32_t)x * kSrcW / w);
    }
    display::gfx->fillScreen(BLACK);
}

extern "C" void display_write_frame(const uint8_t *data[]) {
    Arduino_TFT *g = tft();
    g->startWrite();
    if (fullscreen) {
        g->writeAddrWindow(0, 0, SCREEN_WIDTH, NES_SCREEN_HEIGHT);
        for (int y = 0; y < NES_SCREEN_HEIGHT; y++) {
            const uint8_t *src = data[y];
            for (int x = 0; x < SCREEN_WIDTH; x++)
                lineBuf[x] = myPalette[src[xmap[x]]];
            g->writePixels(lineBuf, SCREEN_WIDTH);
        }
    } else {
        g->writeAddrWindow(fit_x, fit_y, kSrcW, NES_SCREEN_HEIGHT);
        for (int y = 0; y < NES_SCREEN_HEIGHT; y++) {
            g->writeIndexedPixels((uint8_t *)(data[y] + kOverscan), myPalette,
                                  kSrcW);
        }
    }
    g->endWrite();
}

extern "C" void display_clear() { display::gfx->fillScreen(BLACK); }
