// Sega Master System / Game Gear core built on a vendored, adapted copy of
// SMS Plus (lib/smsplus; core/ only, no shell -- non-commercial license for
// most files, GPLv2 for some individual files, see lib/smsplus/LICENSE and
// per-file headers). Structured like gb_core.cpp: dedicated task, PSRAM
// frame buffer, synchronous blit (no separate core-0 blit task for this
// first pass -- keeps it closer to nes_video.cpp's simpler proven pattern).

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_task_wdt.h>

extern "C" {
#include "shared.h"
}

#include "../config/pins.h"
#include "../hal/audio.h"
#include "../hal/display.h"
#include "../hal/input.h"
#include "sms_core.h"

namespace smscore {

static String gRomPath;
static bool gIsGG = false;

// SMS's VDP can switch to 224/240-line "extended" modes mid-game (bitmap.
// viewport.h changes -- see vdp.c viewport_check(), SMS-only; GG's viewport
// never changes after load()). Sized for the tallest of those so a mode
// switch can never write past the end of this buffer, regardless of which
// mode a given game actually uses.
static const int kBufW = 256;
static const int kBufH = 240;
static uint16_t *gFrame = nullptr;  // PSRAM, kBufW*kBufH, bitmap.data points here

// scale maps: internal bitmap -> panel (320x240)
static int xmap[SCREEN_WIDTH];
static int ymap[SCREEN_HEIGHT];
static int ymapSrcH = 0;  // viewport height these ymap entries were built for

static void computeXmap() {
    int srcW = gIsGG ? 160 : kBufW;
    int srcX0 = gIsGG ? 48 : 0;  // GG's 160x144 window is centred in the 256x192 field
    for (int x = 0; x < SCREEN_WIDTH; x++)
        xmap[x] = srcX0 + (int)((uint32_t)x * srcW / SCREEN_WIDTH);
}
static void computeYmap(int srcH, int srcY0) {
    for (int y = 0; y < SCREEN_HEIGHT; y++)
        ymap[y] = srcY0 + (int)((uint32_t)y * srcH / SCREEN_HEIGHT);
    ymapSrcH = srcH;
}

// ---- battery SRAM (cart.sram, fixed 32KB) -- called by the core itself
// (system_reset() / system_poweroff()) as well as our own periodic timer.
static String savePath() {
    int dot = gRomPath.lastIndexOf('.');
    return (dot > 0 ? gRomPath.substring(0, dot) : gRomPath) + ".sav";
}

extern "C" void system_manage_sram(uint8_t *sram, int slot, int mode) {
    (void)slot;
    if (mode == SRAM_LOAD) {
        FILE *f = fopen(savePath().c_str(), "rb");
        if (!f) return;
        fread(sram, 1, 0x8000, f);
        fclose(f);
    } else {
        FILE *f = fopen(savePath().c_str(), "wb");
        if (!f) return;
        fwrite(sram, 1, 0x8000, f);
        fclose(f);
    }
}

// ---- save states ------------------------------------------------------
// SMS Plus already ships a complete, byte-stream state_save()/state_load()
// (state.c) that writes straight into/out of the live global structs (no
// large stack staging buffer involved) -- just needed a real FILE* handed
// to it, same shape as everything else in this project.
static String statePath() {
    int dot = gRomPath.lastIndexOf('.');
    return (dot > 0 ? gRomPath.substring(0, dot) : gRomPath) + ".st0";
}

bool saveState() {
    FILE *f = fopen(statePath().c_str(), "wb");
    if (!f) return false;
    system_save_state(f);
    fclose(f);
    return true;
}

bool loadState() {
    FILE *f = fopen(statePath().c_str(), "rb");
    if (!f) return false;
    system_load_state(f);
    fclose(f);
    return true;
}

// ---- API ---------------------------------------------------------------
bool load(const String &vfsPath, bool isGameGear) {
    gRomPath = vfsPath;
    gIsGG = isGameGear;

    FILE *f = fopen(vfsPath.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return false;
    }
    uint8_t *tmp = (uint8_t *)ps_malloc(sz);
    if (!tmp) {
        fclose(f);
        return false;
    }
    size_t rd = fread(tmp, 1, sz, f);
    fclose(f);
    if ((long)rd != sz) {
        free(tmp);
        return false;
    }

    sms.console = gIsGG ? CONSOLE_GG : CONSOLE_SMS;

    // load_rom_mem() copies into its own ps_malloc'd cart.rom (see the
    // adapted loadrom.c) -- this staging buffer is done with right after.
    int ok = load_rom_mem(tmp, (size_t)sz);
    free(tmp);
    if (!ok) return false;

    if (!gFrame) gFrame = (uint16_t *)ps_malloc((size_t)kBufW * kBufH * 2);
    if (!gFrame) return false;

    bitmap.width = kBufW;
    bitmap.height = kBufH;
    bitmap.depth = 16;
    bitmap.granularity = 2;
    bitmap.data = (unsigned char *)gFrame;
    bitmap.pitch = kBufW * 2;
    bitmap.viewport.x = gIsGG ? 48 : 0;
    bitmap.viewport.y = gIsGG ? 24 : 0;
    bitmap.viewport.w = gIsGG ? 160 : 256;
    bitmap.viewport.h = gIsGG ? 144 : 192;

    snd.fps = FPS_NTSC;
    snd.fm_clock = CLOCK_NTSC;
    snd.psg_clock = CLOCK_NTSC;
    snd.sample_rate = audio::kSampleRate;
    snd.mixer_callback = nullptr;  // sound_init() fills in the default mixer

    sms.territory = TERRITORY_EXPORT;
    sms.use_fm = 0;  // PSG only for now -- FM (YM2413) is a rare SMS-only expansion

    system_init();
    system_poweron();

    computeXmap();
    computeYmap(bitmap.viewport.h, bitmap.viewport.y);

    Serial.printf("[SMS] loaded rom=%ld console=%s mapper=%d crc=%08X\n", sz,
                  gIsGG ? "GG" : "SMS", cart.mapper, (unsigned)cart.crc);
    return true;
}

static void blit() {
    if (!gIsGG && bitmap.viewport.h != ymapSrcH)
        computeYmap(bitmap.viewport.h, bitmap.viewport.y);  // SMS mode switch (192/224/240 lines)

    Arduino_TFT *g = static_cast<Arduino_TFT *>(display::gfx);
    static uint16_t line[SCREEN_WIDTH];
    g->startWrite();
    g->writeAddrWindow(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    for (int y = 0; y < SCREEN_HEIGHT; y++) {
        const uint16_t *row = gFrame + (size_t)ymap[y] * kBufW;
        for (int x = 0; x < SCREEN_WIDTH; x++) line[x] = row[xmap[x]];
        g->writePixels(line, SCREEN_WIDTH);
    }
    g->endWrite();
}

void run() {
    display::gfx->fillScreen(BLACK);
    input::flush();
    esp_task_wdt_add(NULL);

    int16_t mono[1024];

    for (;;) {
        uint32_t frameStart = millis();
        input::poll();

        if (input::pressed(input::LOG_BACK)) {
            system_manage_sram(cart.sram, SLOT_CART, SRAM_SAVE);
            esp_task_wdt_delete(NULL);
            return;
        }

        // Quicksave/quickload: hold Start(E) + tap Up/Down, same gesture as
        // the other two cores. Up/Down withheld from the real d-pad this
        // frame so the tap doesn't also register as a move.
        bool suppressUpDown = false;
        if (input::held(input::LOG_START)) {
            if (input::pressed(input::LOG_UP)) {
                audio::beep(1568, 25);
                audio::beep(2093, 40);
                saveState();
                suppressUpDown = true;
            } else if (input::pressed(input::LOG_DOWN)) {
                suppressUpDown = true;
                if (loadState()) {
                    audio::beep(2093, 25);
                    audio::beep(1568, 40);
                } else {
                    audio::beep(220, 120);
                }
            }
        }

        uint32_t pad = 0;
        if (input::held(input::LOG_UP) && !suppressUpDown) pad |= INPUT_UP;
        if (input::held(input::LOG_DOWN) && !suppressUpDown) pad |= INPUT_DOWN;
        if (input::held(input::LOG_LEFT)) pad |= INPUT_LEFT;
        if (input::held(input::LOG_RIGHT)) pad |= INPUT_RIGHT;
        if (input::held(input::LOG_A)) pad |= INPUT_BUTTON1;
        if (input::held(input::LOG_B)) pad |= INPUT_BUTTON2;
        sms_input.pad[0] = pad;
        // Real SMS games read Pause here; GG games read Start instead (the
        // core routes each to the right port internally based on
        // sms.console). Feeding the raw held state each frame is correct --
        // system_frame() already edge-detects pause internally.
        sms_input.system =
            input::held(input::LOG_START) ? (gIsGG ? INPUT_START : INPUT_PAUSE) : 0;

        system_frame(0);

        if (snd.enabled) {
            int n = snd.sample_count;
            if (n > (int)(sizeof(mono) / sizeof(mono[0])))
                n = sizeof(mono) / sizeof(mono[0]);
            // MAX98357A is a mono amp anyway -- downmix stereo to mono here
            // rather than widen the shared audio HAL for one core.
            for (int i = 0; i < n; i++)
                mono[i] = (int16_t)((snd.output[0][i] + snd.output[1][i]) / 2);
            audio::pushSamples(mono, n);
        }

        blit();

        static uint32_t lastSave = 0;
        if (millis() - lastSave > 8000) {
            system_manage_sram(cart.sram, SLOT_CART, SRAM_SAVE);
            lastSave = millis();
        }

        while (millis() - frameStart < 16) taskYIELD();
        esp_task_wdt_reset();
    }
}

void teardown() {
    system_manage_sram(cart.sram, SLOT_CART, SRAM_SAVE);
    if (cart.rom) {
        free(cart.rom);
        cart.rom = nullptr;
    }
}

}  // namespace smscore
