// Game Boy / GBC core built on Peanut-GB (lib/peanut_gb, MIT).
// Video is scaled to fill the panel height; battery RAM persists to a .srm
// file next to the ROM (so progress survives power-off).

#define ENABLE_SOUND 0  // GB APU not wired yet
#define ENABLE_LCD 1

// CGB (Game Boy Color) support via the froggestspirit Peanut-GB fork (MIT).
// CGB output is RGB565 directly; DMG games use our green palette.
#define PEANUT_GB_USE_RGB565 1
#define PEANUT_GB_CGB_SUPPORT 1

#include <Arduino.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <esp_task_wdt.h>

// This fork's header has C-style narrowing initializers that C++ rejects;
// it also relies on <string.h> being included first (done above).
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wnarrowing"
#include <peanut_gb.h>
#pragma GCC diagnostic pop

#include "../config/pins.h"
#include "../hal/audio.h"
#include "../hal/display.h"
#include "../hal/input.h"
#include "../sys/reboot.h"
#include "gb_core.h"

// This Peanut-GB fork doesn't export JOYPAD_* macros. The joypad byte is
// active-low with this bit order (see joypad_bits in peanut_gb.h):
//   a=bit0 b=bit1 select=bit2 start=bit3 right=bit4 left=bit5 up=bit6 down=bit7
#ifndef JOYPAD_A
#define JOYPAD_A 0x01
#define JOYPAD_B 0x02
#define JOYPAD_SELECT 0x04
#define JOYPAD_START 0x08
#define JOYPAD_RIGHT 0x10
#define JOYPAD_LEFT 0x20
#define JOYPAD_UP 0x40
#define JOYPAD_DOWN 0x80
#endif

namespace gbcore {

struct GbPriv {
    uint8_t *rom;
    size_t romSize;
    uint8_t *ram;
    size_t ramSize;
};

static GbPriv gp = {nullptr, 0, nullptr, 0};
static struct gb_s gb;

// Two frame buffers so the blit (core 0) can push one while emulation (core 1)
// renders into the other — nearly doubles the frame rate.
static uint16_t gbFrames[2][LCD_HEIGHT][LCD_WIDTH];
static uint16_t (*gDraw)[LCD_WIDTH] = gbFrames[0];  // draw_line's target
static QueueHandle_t gBlitQ = nullptr;
static SemaphoreHandle_t gBlitIdle = nullptr;
static String gRomPath;

// Classic DMG green-grey palette (4 shades), RGB565
static const uint16_t gbPal[4] = {0xE7F3, 0x8E8E, 0x334A, 0x0902};

// scale maps: 160x144 -> centred, fills the 240px height
static int xmapGb[SCREEN_WIDTH];
static int ymapGb[SCREEN_HEIGHT];

// ---- CGB colour LUT --------------------------------------------------------
// The CGB palette is designed for the original dim GBC screen; on a vivid
// modern LCD it looks flat. We rebuild a display-ready lookup once per frame:
// expand to the full range (brighter) and push saturation up (more vivid).
static uint16_t gCgbLut[0x40];

static inline uint16_t boost565(uint16_t c) {
    // Expand 5/6/5 -> 8/8/8 with bit replication (uses the full 0-255 range).
    int r = (c >> 11) & 0x1F; r = (r << 3) | (r >> 2);
    int g = (c >> 5) & 0x3F;  g = (g << 2) | (g >> 4);
    int b = c & 0x1F;         b = (b << 3) | (b >> 2);
    // Saturation *1.3125 (21/16) around luma.
    int gray = (r * 77 + g * 150 + b * 29) >> 8;
    r = gray + ((r - gray) * 21) / 16;
    g = gray + ((g - gray) * 21) / 16;
    b = gray + ((b - gray) * 21) / 16;
    if (r < 0) r = 0; else if (r > 255) r = 255;
    if (g < 0) g = 0; else if (g > 255) g = 255;
    if (b < 0) b = 0; else if (b > 255) b = 255;
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

// Rebuild gCgbLut from the emulator's live palette (RGB555, R:14-10 G:9-5
// B:4-0 -> shift up to RGB565, then boost).
static void rebuildCgbLut() {
    for (int i = 0; i < 0x40; i++) {
        uint16_t raw = gb.cgb.fixPalette[i];
        uint16_t c565 = ((raw & 0x7FE0) << 1) | (raw & 0x001F);
        gCgbLut[i] = display::dimColor(boost565(c565));
    }
}

// DMG green palette after software brightness (rebuilt at load()).
static uint16_t gbShade[4];
static void rebuildDmgShades() {
    for (int i = 0; i < 4; i++) gbShade[i] = display::dimColor(gbPal[i]);
}

// ---- Peanut-GB callbacks ---------------------------------------------------
static uint8_t rom_read(struct gb_s *g, const uint_fast32_t addr) {
    GbPriv *p = (GbPriv *)g->direct.priv;
    return (addr < p->romSize) ? p->rom[addr] : 0xFF;
}
static uint8_t ram_read(struct gb_s *g, const uint_fast32_t addr) {
    GbPriv *p = (GbPriv *)g->direct.priv;
    return (p->ram && addr < p->ramSize) ? p->ram[addr] : 0xFF;
}
static void ram_write(struct gb_s *g, const uint_fast32_t addr,
                      const uint8_t v) {
    GbPriv *p = (GbPriv *)g->direct.priv;
    if (p->ram && addr < p->ramSize) p->ram[addr] = v;
}
static void gb_err(struct gb_s *g, const enum gb_error_e e, const uint16_t a) {
    (void)g;
    Serial.printf("[GB] error %d @ %04X\n", (int)e, a);
}
static void draw_line(struct gb_s *g, const uint8_t *pixels,
                      const uint_fast8_t line) {
#if PEANUT_GB_CGB_SUPPORT
    if (g->cgb.cgbMode) {
        // Each byte is a palette index (0x00-0x3F); gCgbLut holds the boosted,
        // display-ready RGB565 colour (rebuilt once per frame in run()).
        for (int x = 0; x < LCD_WIDTH; x++)
            gDraw[line][x] = gCgbLut[pixels[x] & 0x3F];
        return;
    }
#endif
    for (int x = 0; x < LCD_WIDTH; x++) {
        gDraw[line][x] = gbShade[pixels[x] & 3];
    }
}

// ---- helpers ---------------------------------------------------------------
static void computeMaps() {
    for (int x = 0; x < SCREEN_WIDTH; x++)
        xmapGb[x] = (int)((uint32_t)x * LCD_WIDTH / SCREEN_WIDTH);
    for (int y = 0; y < SCREEN_HEIGHT; y++)
        ymapGb[y] = (int)((uint32_t)y * LCD_HEIGHT / SCREEN_HEIGHT);
}

static String savePath() {
    int dot = gRomPath.lastIndexOf('.');
    return (dot > 0 ? gRomPath.substring(0, dot) : gRomPath) + ".srm";
}
static void loadBattery() {
    if (!gp.ram || !gp.ramSize) return;
    FILE *f = fopen(savePath().c_str(), "rb");
    if (!f) return;
    fread(gp.ram, 1, gp.ramSize, f);
    fclose(f);
}
static void saveBattery() {
    if (!gp.ram || !gp.ramSize) return;
    FILE *f = fopen(savePath().c_str(), "wb");
    if (!f) return;
    fwrite(gp.ram, 1, gp.ramSize, f);
    fclose(f);
}

// ---- save states -------------------------------------------------------
// Quicksave/quickload: unlike the .srm battery save above (cart RAM only),
// this snapshots the *whole* emulator -- CPU, PPU, timers, WRAM/VRAM/HRAM/
// OAM are all inline arrays inside struct gb_s, so a raw copy of it already
// covers them -- plus cart RAM separately, since that lives outside gb_s in
// our own GbPriv buffer. One slot, stored as "<rom>.st0" next to the ROM.
struct GbStateHeader {
    uint32_t magic;       // 'GBST'
    uint32_t version;     // bump if this layout ever changes
    uint32_t structSize;  // sizeof(gb) at save time -- catches a stale state
                          // after a firmware rebuild shifts the struct layout
    uint32_t romChecksum; // catches loading another game's state
    uint32_t cartRamSize;
};
static const uint32_t kGbStateMagic = 0x54534247u;    // "GBST"
static const uint32_t kGbStateVersion = 1;

static String statePath() {
    int dot = gRomPath.lastIndexOf('.');
    return (dot > 0 ? gRomPath.substring(0, dot) : gRomPath) + ".st0";
}

// Not a real hash -- just enough to catch "this state is for a different
// ROM" using the title + header-checksum bytes every GB/GBC header has.
static uint32_t romIdentity() {
    uint32_t c = 0;
    for (uint32_t i = 0x134; i <= 0x14D && i < gp.romSize; i++)
        c = c * 31 + gp.rom[i];
    return c;
}

bool saveState() {
    if (!gp.rom) return false;
    FILE *f = fopen(statePath().c_str(), "wb");
    if (!f) return false;
    GbStateHeader hdr = {kGbStateMagic, kGbStateVersion, (uint32_t)sizeof(gb),
                         romIdentity(), (uint32_t)gp.ramSize};
    bool ok = fwrite(&hdr, sizeof(hdr), 1, f) == 1 &&
             fwrite(&gb, sizeof(gb), 1, f) == 1;
    if (ok && gp.ramSize) ok = fwrite(gp.ram, 1, gp.ramSize, f) == gp.ramSize;
    fclose(f);
    Serial.printf("[GB] saveState: %s\n", ok ? "ok" : "FAILED");
    return ok;
}

bool loadState() {
    if (!gp.rom) return false;
    FILE *f = fopen(statePath().c_str(), "rb");
    if (!f) return false;

    GbStateHeader hdr;
    bool ok = fread(&hdr, sizeof(hdr), 1, f) == 1 &&
             hdr.magic == kGbStateMagic && hdr.version == kGbStateVersion &&
             hdr.structSize == sizeof(gb) && hdr.romChecksum == romIdentity() &&
             hdr.cartRamSize == gp.ramSize;
    if (!ok) {
        fclose(f);
        Serial.println("[GB] loadState skipped: header mismatch (wrong game, or built from a different firmware)");
        return false;
    }

    // struct gb_s is ~50KB (32KB WRAM + 16KB VRAM inline, plus HRAM/OAM/
    // palettes) -- nowhere near safe as a stack local inside a task with a
    // 32KB stack (see emu::runGb). Stage it through PSRAM instead, same as
    // every other big buffer in this codebase (ROM, cart RAM, menu index).
    // This also means a short/corrupt read leaves the live `gb` untouched
    // instead of corrupting a game that's still running.
    struct gb_s *loaded = (struct gb_s *)ps_malloc(sizeof(struct gb_s));
    if (!loaded) {
        fclose(f);
        Serial.println("[GB] loadState failed: no memory for staging buffer");
        return false;
    }
    ok = fread(loaded, sizeof(*loaded), 1, f) == 1;
    if (ok && gp.ramSize) ok = fread(gp.ram, 1, gp.ramSize, f) == gp.ramSize;
    fclose(f);
    if (!ok) {
        free(loaded);
        Serial.println("[GB] loadState failed: short/corrupt file");
        return false;
    }

    // This session's own callback/pointer fields are only valid for this
    // process -- the file's copies (from whatever session wrote them) are
    // not trustworthy after a reboot, so preserve the live ones and restore
    // them after the raw copy instead of trusting what's on disk.
    auto romRead = gb.gb_rom_read;
    auto ramRead = gb.gb_cart_ram_read;
    auto ramWrite = gb.gb_cart_ram_write;
    auto errCb = gb.gb_error;
    auto serialTx = gb.gb_serial_tx;
    auto serialRx = gb.gb_serial_rx;
    auto lcdCb = gb.display.lcd_draw_line;
    void *priv = gb.direct.priv;

    gb = *loaded;
    free(loaded);
    gb.gb_rom_read = romRead;
    gb.gb_cart_ram_read = ramRead;
    gb.gb_cart_ram_write = ramWrite;
    gb.gb_error = errCb;
    gb.gb_serial_tx = serialTx;
    gb.gb_serial_rx = serialRx;
    gb.display.lcd_draw_line = lcdCb;
    gb.direct.priv = priv;
    Serial.println("[GB] loadState: ok");
    return true;
}

// ---- API -------------------------------------------------------------------
bool load(const String &vfsPath) {
    gRomPath = vfsPath;
    FILE *f = fopen(vfsPath.c_str(), "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return false;
    }
    gp.rom = (uint8_t *)ps_malloc(sz);
    if (!gp.rom) {
        fclose(f);
        return false;
    }
    size_t rd = fread(gp.rom, 1, sz, f);
    fclose(f);
    if ((long)rd != sz) {
        free(gp.rom);
        gp.rom = nullptr;
        return false;
    }
    gp.romSize = sz;
    gp.ram = nullptr;
    gp.ramSize = 0;

    enum gb_init_error_e e =
        gb_init(&gb, rom_read, ram_read, ram_write, gb_err, &gp);
    if (e != GB_INIT_NO_ERROR) {
        free(gp.rom);
        gp.rom = nullptr;
        Serial.printf("[GB] init failed: %d\n", (int)e);
        return false;
    }

#if PEANUT_GB_CGB_SUPPORT
    if (gp.romSize > 0x0143 && (gp.rom[0x0143] == 0x80 || gp.rom[0x0143] == 0xC0)) {
        gb.cgb.cgbMode = 1;
        gb.cpu_reg.a = 0x11;
    } else {
        gb.cgb.cgbMode = 0;
        gb.cpu_reg.a = 0x01;
    }
#else
    gb.cpu_reg.a = 0x01;
#endif

    size_t save_sz = gb_get_save_size(&gb);
    if (save_sz > 0) {
        gp.ramSize = save_sz;
        gp.ram = (uint8_t *)ps_malloc(gp.ramSize);
        if (gp.ram) {
            memset(gp.ram, 0, gp.ramSize);
            loadBattery();
        }
    }
    gb_init_lcd(&gb, draw_line);
    computeMaps();
    rebuildDmgShades();  // apply current brightness to the DMG palette
    Serial.printf("[GB] loaded rom=%u flag=%02X cgbMode=%d mbc=%d ramSize=%u\n",
                  (unsigned)gp.romSize, gp.rom[0x0143], (int)gb.cgb.cgbMode,
                  (int)gb.mbc, (unsigned)gp.ramSize);
    return true;
}

static void blitBuf(uint16_t (*fr)[LCD_WIDTH]) {
    Arduino_TFT *g = static_cast<Arduino_TFT *>(display::gfx);
    static uint16_t line[SCREEN_WIDTH];
    g->startWrite();
    g->writeAddrWindow(0, 0, SCREEN_WIDTH, SCREEN_HEIGHT);
    for (int y = 0; y < SCREEN_HEIGHT; y++) {
        const uint16_t *row = fr[ymapGb[y]];
        for (int x = 0; x < SCREEN_WIDTH; x++) line[x] = row[xmapGb[x]];
        g->writePixels(line, SCREEN_WIDTH);
    }
    g->endWrite();
}

// Blit worker: pinned to core 0, blits whichever buffer core 1 hands it while
// core 1 is already emulating the next frame.
static void blitTaskFn(void *arg) {
    (void)arg;
    for (;;) {
        int idx = 0;
        xQueueReceive(gBlitQ, &idx, portMAX_DELAY);
        blitBuf(gbFrames[idx]);
        xSemaphoreGive(gBlitIdle);
    }
}

void run() {
    display::gfx->fillScreen(BLACK);
    input::flush();  // don't let a stale menu-screen press bleed into the game

    // Spin up the core-0 blit worker once; later launches reuse it.
    if (!gBlitQ) {
        gBlitQ = xQueueCreate(1, sizeof(int));
        gBlitIdle = xSemaphoreCreateBinary();
        xSemaphoreGive(gBlitIdle);  // blitter starts idle
        xTaskCreatePinnedToCore(blitTaskFn, "gbBlit", 4096, nullptr, 6, nullptr,
                                0);
    }

    // Subscribe this task to the liveness watchdog (see main.cpp): reset
    // once per completed frame below, so a stall on the blit handoff or an
    // SD write that never returns gets recovered automatically instead of
    // freezing the console.
    esp_task_wdt_add(NULL);

    int emuIdx = 0;
    for (;;) {
        uint32_t frameStart = millis();
        input::poll();

        // BACK (button F) is the one, deterministic way to exit a game --
        // Start (button E) stays strictly Start, fed straight to the GB core
        // below with no secondary "double-tap to exit" meaning layered on
        // top of it.
        if (input::pressed(input::LOG_BACK)) {
            saveBattery();
            esp_task_wdt_delete(NULL);
            return;
        }

        // Quicksave/quickload: hold Start (E) and tap Up/Down. A held Start
        // still reaches the GB core as Start too (see the joypad feed below)
        // -- a minor, harmless side effect (e.g. it may also open a game's
        // own pause menu for the moment E is held), traded for not needing
        // a whole new physical gesture on a shield with no spare buttons.
        // The Up/Down tap itself is NOT also fed to the game as a real
        // directional press this frame (suppressed below), so it can't leak
        // through as an accidental move the instant the state is captured.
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
                    audio::beep(220, 120);  // low buzz: no state to load
                }
            }
        }

        // Turbo/fast-forward: hold Start(E) + B(F) together. B used to
        // silently stop reaching the game after ~400ms of being held alone
        // (turbo took over instead) -- that ate any game's hold-to-attack/
        // charge/run input, which read as "the action button doesn't work
        // at all". B is now always just B, exactly like real GB hardware,
        // no matter how long it's held. While the combo is active, Start/B
        // are withheld from the game for that instant (so triggering turbo
        // doesn't also pause the game or throw a stray attack).
        bool ff = input::held(input::LOG_START) && input::held(input::LOG_B);

        uint8_t jp = 0xFF;  // active low
        if (input::held(input::LOG_UP) && !suppressUpDown) jp &= ~JOYPAD_UP;
        if (input::held(input::LOG_DOWN) && !suppressUpDown) jp &= ~JOYPAD_DOWN;
        if (input::held(input::LOG_LEFT)) jp &= ~JOYPAD_LEFT;
        if (input::held(input::LOG_RIGHT)) jp &= ~JOYPAD_RIGHT;
        if (input::held(input::LOG_A)) jp &= ~JOYPAD_A;
        if (input::held(input::LOG_B) && !ff) jp &= ~JOYPAD_B;
        if (input::held(input::LOG_START) && !ff) jp &= ~JOYPAD_START;
        if (input::held(input::LOG_SELECT)) jp &= ~JOYPAD_SELECT;
        gb.direct.joypad = jp;

        // Emulate into the buffer that's NOT being displayed.
        gDraw = gbFrames[emuIdx];
#if PEANUT_GB_CGB_SUPPORT
        if (gb.cgb.cgbMode) rebuildCgbLut();  // refresh boosted colours
#endif
        int frames = ff ? 4 : 1;
        uint32_t t0 = millis();
        for (int i = 0; i < frames; i++) gb_run_frame(&gb);
        uint32_t emuMs = millis() - t0;

        // Hand the finished buffer to the core-0 blitter, then flip so the next
        // frame renders elsewhere while this one is pushed to the panel.
        uint32_t t1 = millis();
        xSemaphoreTake(gBlitIdle, portMAX_DELAY);  // wait if blitter is behind
        uint32_t waitMs = millis() - t1;
        xQueueSend(gBlitQ, &emuIdx, portMAX_DELAY);
        emuIdx ^= 1;

        // Heartbeat: emu time + how long we stalled waiting on the blitter.
        static uint32_t fcount = 0;
        if ((fcount++ % 60) == 0) {
            Serial.printf("[GB] f=%u emu=%ums wait=%ums px=%04X cgb=%d\n",
                          (unsigned)fcount, (unsigned)emuMs, (unsigned)waitMs,
                          gbFrames[emuIdx ^ 1][72][80], (int)gb.cgb.cgbMode);
        }

        static uint32_t lastSave = 0;
        if (millis() - lastSave > 8000) {
            saveBattery();
            lastSave = millis();
        }

        if (!ff)
            while (millis() - frameStart < 16) taskYIELD();
        else
            taskYIELD();  // turbo never blocks on the 16ms wait -- yield
                          // explicitly so the idle task (and its watchdog
                          // reset) still get scheduled during long holds

        esp_task_wdt_reset();  // frame completed -> prove we're still alive
    }
}

void teardown() {
    saveBattery();
    if (gp.rom) {
        free(gp.rom);
        gp.rom = nullptr;
    }
    if (gp.ram) {
        free(gp.ram);
        gp.ram = nullptr;
    }
    gp.romSize = gp.ramSize = 0;
}

}  // namespace gbcore