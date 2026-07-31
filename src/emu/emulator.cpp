#include "emulator.h"

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include <esp_task_wdt.h>

#include "../config/pins.h"
#include "../hal/display.h"
#include "../hal/input.h"
#include "gb_core.h"
#include "genesis_core.h"
#include "sms_core.h"

extern "C" {
#include <nofrendo.h>
}

namespace emu {

// SD is mounted on the VFS at "/sd"; cores open the ROM with fopen().
static String gRomVfsPath;
static Core gActive = CORE_NONE;

Core active() { return gActive; }

// ---------------------------------------------------------------------------
// NES core (nofrendo)
// ---------------------------------------------------------------------------
static char gPathBuf[256];
static volatile bool gNesDone = false;

static void nesTaskFn(void *arg) {
    char *argv[1] = {gPathBuf};
    nofrendo_main(1, argv);  // blocks; returns only if nofrendo powers off
    esp_task_wdt_delete(NULL);  // unsubscribe before this task handle dies
    gNesDone = true;
    vTaskDelete(NULL);
}

static void runNes() {
    strncpy(gPathBuf, gRomVfsPath.c_str(), sizeof(gPathBuf) - 1);
    gPathBuf[sizeof(gPathBuf) - 1] = '\0';

    display::gfx->fillScreen(BLACK);
    input::flush();  // don't let a stale menu-screen press bleed into the game
    gNesDone = false;
    // 6502 + PPU + mappers recurse deeply: give the core its own 32KB stack
    // on core 1 (display blit + audio run on core 0).
    xTaskCreatePinnedToCore(nesTaskFn, "nes", 32768, nullptr, 5, nullptr, 1);
    while (!gNesDone) vTaskDelay(pdMS_TO_TICKS(250));
}

// ---------------------------------------------------------------------------
// Game Boy / GBC core lives in gb_core.cpp (Peanut-GB). Like the NES core
// above, it used to run straight on the Arduino loopTask, which only gets
// the framework's default ~8KB stack. That was fine for the title screen
// (shallow calls, few sprites) but the CPU+PPU interpreter's call depth
// grows once real gameplay starts (more scanline work, the CGB LUT rebuild,
// deeper opcode dispatch) -- on real hardware this showed up as a crash/
// reboot right as gameplay began, which is a classic stack-overflow
// signature. Give it its own generously-sized task, exactly like nofrendo.
// ---------------------------------------------------------------------------
static volatile bool gGbDone = false;

static void gbTaskFn(void *arg) {
    (void)arg;
    gbcore::run();  // blocks; returns on BACK / double-tap exit
    gGbDone = true;
    vTaskDelete(NULL);
}

static void runGb() {
    gGbDone = false;
    xTaskCreatePinnedToCore(gbTaskFn, "gb", 32768, nullptr, 5, nullptr, 1);
    while (!gGbDone) vTaskDelay(pdMS_TO_TICKS(250));
}

// ---------------------------------------------------------------------------
// Sega Master System / Game Gear core lives in sms_core.cpp (vendored SMS
// Plus). Same dedicated-task pattern as GB/NES above.
// ---------------------------------------------------------------------------
static volatile bool gSmsDone = false;

static void smsTaskFn(void *arg) {
    (void)arg;
    smscore::run();
    gSmsDone = true;
    vTaskDelete(NULL);
}

static void runSms() {
    gSmsDone = false;
    xTaskCreatePinnedToCore(smsTaskFn, "sms", 32768, nullptr, 5, nullptr, 1);
    while (!gSmsDone) vTaskDelay(pdMS_TO_TICKS(250));
}

// ---------------------------------------------------------------------------
// Sega Genesis / Mega Drive core lives in genesis_core.cpp (vendored
// Gwenesis). Same dedicated-task pattern as the others above.
// ---------------------------------------------------------------------------
static volatile bool gGenesisDone = false;

static void genesisTaskFn(void *arg) {
    (void)arg;
    genesiscore::run();
    gGenesisDone = true;
    vTaskDelete(NULL);
}

static void runGenesis() {
    gGenesisDone = false;
    xTaskCreatePinnedToCore(genesisTaskFn, "genesis", 32768, nullptr, 5, nullptr, 1);
    while (!gGenesisDone) vTaskDelay(pdMS_TO_TICKS(250));
}

// ---------------------------------------------------------------------------
// Router
// ---------------------------------------------------------------------------
static bool endsWithCI(const String &s, const char *suffix) {
    int n = strlen(suffix);
    if (s.length() < n) return false;
    return strcasecmp(s.c_str() + s.length() - n, suffix) == 0;
}

bool loadRom(const String &path) {
    teardown();  // free whatever the previous core held
    gRomVfsPath = String("/sd") + path;  // "/roms/x.nes" -> "/sd/roms/x.nes"

    if (endsWithCI(path, ".nes")) {
        FILE *f = fopen(gRomVfsPath.c_str(), "rb");
        if (!f) return false;
        uint8_t hdr[4] = {0};
        size_t rd = fread(hdr, 1, 4, f);
        fclose(f);
        if (rd != 4 || memcmp(hdr, "NES\x1a", 4) != 0) return false;
        gActive = CORE_NES;
        return true;
    }

    if (endsWithCI(path, ".gb") || endsWithCI(path, ".gbc")) {
        if (!gbcore::load(gRomVfsPath)) return false;
        gActive = CORE_GB;
        return true;
    }

    if (endsWithCI(path, ".sms") || endsWithCI(path, ".gg")) {
        bool isGG = endsWithCI(path, ".gg");
        if (!smscore::load(gRomVfsPath, isGG)) return false;
        gActive = CORE_SMS;
        return true;
    }

    if (endsWithCI(path, ".md") || endsWithCI(path, ".gen") || endsWithCI(path, ".bin")) {
        if (!genesiscore::load(gRomVfsPath)) return false;
        gActive = CORE_GENESIS;
        return true;
    }

    gActive = CORE_NONE;
    return false;
}

void run() {
    switch (gActive) {
        case CORE_NES:
            runNes();
            break;
        case CORE_GB:
            runGb();
            break;
        case CORE_SMS:
            runSms();
            break;
        case CORE_GENESIS:
            runGenesis();
            break;
        default:
            break;
    }
}

void teardown() {
    switch (gActive) {
        case CORE_NES:
            // nofrendo's PSRAM is reclaimed by the reboot used to exit a game;
            // a future clean-exit path would call nes_destroy() here.
            break;
        case CORE_GB:
            gbcore::teardown();
            break;
        case CORE_SMS:
            smscore::teardown();
            break;
        case CORE_GENESIS:
            genesiscore::teardown();
            break;
        default:
            break;
    }
    gActive = CORE_NONE;
}

}  // namespace emu
