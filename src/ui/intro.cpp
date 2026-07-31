#include "intro.h"

#include "../config/pins.h"
#include "../hal/audio.h"
#include "../hal/display.h"
#include "../hal/input.h"

namespace intro {

static const uint16_t COL_CYAN = 0x07FF;
static const uint16_t COL_MAGENTA = 0xF81F;
static const uint16_t COL_YELLOW = 0xFFE0;
static const uint16_t COL_GREEN = 0x07E0;
static const uint16_t COL_RED = 0xF800;
static const uint16_t COL_WHITE = 0xFFFF;
static const uint16_t COL_GREY = 0x8410;
static const uint16_t COL_DGREY = 0x39E7;

static Arduino_GFX *g() { return display::gfx; }

static int textW(const char *s, uint8_t size) {
    return (int)strlen(s) * 6 * size;
}

// Opaque centered text (bg fill clears the glyph cells -> flicker-free redraw)
static void ctext(const char *s, int y, uint8_t size, uint16_t color,
                  uint16_t bg) {
    int x = (SCREEN_WIDTH - textW(s, size)) / 2;
    g()->setTextSize(size);
    g()->setTextColor(color, bg);
    g()->setCursor(x, y);
    g()->print(s);
}

// easeOutCubic
static float ease(float t) {
    float u = 1.0f - t;
    return 1.0f - u * u * u;
}

// Poll input; true if the user wants to skip the intro.
static bool skip() {
    input::poll();
    return input::pressed(input::LOG_A) || input::pressed(input::LOG_B) ||
           input::pressed(input::LOG_START) || input::held(input::LOG_A);
}

#define STEP_OR_SKIP(ms)      \
    do {                      \
        if (skip()) return 1; \
        delay(ms);            \
    } while (0)

// --- studio card: name slides up smoothly, underline sweeps in --------------
static int phaseStudio() {
    auto *gfx = g();
    gfx->fillScreen(BLACK);
    ctext("- P R E S E N T S -", 58, 1, COL_GREY, BLACK);

    const char *name = kAuthorName;
    uint8_t sz = 3;
    int nameW = textW(name, sz);
    int nx = (SCREEN_WIDTH - nameW) / 2;
    int y0 = 150, y1 = 96;
    int prevY = y0;
    const int N = 26;
    for (int f = 0; f <= N; f++) {
        int y = y0 + (int)((y1 - y0) * ease((float)f / N));
        if (prevY > y)  // moving up: clear the vacated strip below
            gfx->fillRect(0, y + 8 * sz, SCREEN_WIDTH, (prevY - y) + 2, BLACK);
        gfx->setTextSize(sz);
        gfx->setTextColor(COL_CYAN, BLACK);
        gfx->setCursor(nx, y);
        gfx->print(name);
        prevY = y;
        STEP_OR_SKIP(14);
    }

    // underline sweep
    int uy = y1 + 8 * sz + 5;
    for (int w = 0; w <= nameW; w += 10) {
        gfx->drawFastHLine(nx, uy, w, COL_MAGENTA);
        STEP_OR_SKIP(8);
    }
    audio::beep(1320, 40);
    STEP_OR_SKIP(500);
    return 0;
}

// --- title: drawn once, opaque, no per-frame clearing -> zero tearing -------
static int phaseTitle() {
    auto *gfx = g();
    gfx->fillScreen(BLACK);

    // glow frame
    for (int i = 0; i < 3; i++)
        gfx->drawRect(6 + i, 6 + i, SCREEN_WIDTH - 12 - 2 * i,
                      SCREEN_HEIGHT - 12 - 2 * i,
                      i == 0 ? COL_CYAN : (i == 1 ? COL_MAGENTA : COL_DGREY));

    // titles appear once with opaque background (each print clears its own
    // cells) and a short beat between them -> clean, no flicker
    ctext("RETRO", 66, 5, COL_CYAN, BLACK);
    audio::beep(880, 45);
    STEP_OR_SKIP(140);
    ctext("CONSOLE", 122, 4, COL_MAGENTA, BLACK);
    audio::beep(1320, 90);
    STEP_OR_SKIP(120);
    ctext("ESP32-S3  -  8-BIT", 172, 1, COL_YELLOW, BLACK);
    STEP_OR_SKIP(650);
    return 0;
}

// --- quick POST readout -----------------------------------------------------
static void postLine(int y, const char *label, bool ok) {
    auto *gfx = g();
    gfx->setTextSize(1);
    gfx->setTextColor(COL_GREY);
    gfx->setCursor(44, y);
    gfx->print(label);
    gfx->setTextColor(ok ? COL_GREEN : COL_RED);
    gfx->setCursor(44 + 6 * 22, y);
    gfx->print(ok ? "OK" : "FAIL");
    audio::beep(ok ? 1400 : 300, 22);
}

static int phasePost(bool sdOk, bool audioOk, bool psramOk) {
    auto *gfx = g();
    gfx->fillScreen(BLACK);
    ctext("SYSTEM CHECK", 22, 2, COL_CYAN, BLACK);
    gfx->drawFastHLine(34, 46, SCREEN_WIDTH - 68, COL_DGREY);

    const char *labels[4] = {"DISPLAY", "PSRAM 8MB", "AUDIO I2S", "SD CARD"};
    bool oks[4] = {true, psramOk, audioOk, sdOk};
    for (int i = 0; i < 4; i++) {
        postLine(66 + i * 18, labels[i], oks[i]);
        STEP_OR_SKIP(150);
    }

    int bx = 44, by = 150, bw = SCREEN_WIDTH - 88, bh = 12;
    gfx->drawRect(bx, by, bw, bh, COL_GREY);
    for (int w = 0; w < bw - 4; w += 8) {
        gfx->fillRect(bx + 2, by + 2, w, bh - 4, COL_MAGENTA);
        STEP_OR_SKIP(10);
    }
    ctext(sdOk ? "READY" : "SD MISSING - USE WIFI UPLOAD", 176, 1,
          sdOk ? COL_GREEN : COL_YELLOW, BLACK);
    audio::beep(1568, 180);
    STEP_OR_SKIP(sdOk ? 600 : 1200);
    return 0;
}

void play(bool sdOk, bool audioOk, bool psramOk) {
    if (phaseStudio()) return;
    if (phaseTitle()) return;
    phasePost(sdOk, audioOk, psramOk);
}

// Quick, clean branded transition (drawn once, opaque -> no tearing).
void signature() {
    auto *gfx = g();
    gfx->fillScreen(BLACK);
    for (int i = 0; i < 2; i++)
        gfx->drawRect(20 + i, 84 + i, SCREEN_WIDTH - 40 - 2 * i, 74 - 2 * i,
                      i == 0 ? COL_CYAN : COL_MAGENTA);
    ctext("RETRO", 96, 4, COL_CYAN, BLACK);
    ctext("CONSOLE", 132, 2, COL_MAGENTA, BLACK);
    audio::beep(1320, 55);
    delay(360);
}

}  // namespace intro
