// Sega Genesis / Mega Drive core built on a vendored, adapted copy of
// Gwenesis (lib/gwenesis; bzhxx/gwenesis, core only -- AGPL-3.0, see
// lib/gwenesis/LICENSE; the vendored classic Z80 core under cpus/Z80 is
// Marat Fayzullin's, separately non-commercial). Gwenesis's core only
// defines the *shape* of the platform glue it needs (audio output buffers,
// a tag-based SaveState backend, per-frame CPU/VDP driving) -- every port
// (this one included) has to supply the actual storage and frame loop.
// The frame loop below is ported from the reference ESP32-S3 Gwenesis
// frontend (esp-cpp/esp-box-emu, single-core/cycle-accurate-audio path)
// and adapted to this project's dedicated-task-per-core / input:: / audio::
// conventions, same shape as sms_core.cpp.

#include <Arduino.h>
#include <stdio.h>
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <esp_task_wdt.h>

#include "../config/pins.h"
#include "../hal/audio.h"
#include "../hal/display.h"
#include "../hal/input.h"
#include "genesis_core.h"

extern "C" {
#include "m68k.h"
#include "z80inst.h"
#include "ym2612.h"
#include "gwenesis_bus.h"
#include "gwenesis_io.h"
#include "gwenesis_vdp.h"
#include "gwenesis_savestate.h"
#include "gwenesis_sn76489.h"

// gwenesis_vdp.h only declares functions -- these globals (defined in
// gwenesis_vdp_mem.c / gwenesis_vdp_gfx.c) are shared informally, the same
// way each core .c file adds its own local extern for whichever ones it
// touches. The REG* macros in gwenesis_vdp.h expand to gwenesis_vdp_regs[]
// accesses, so anything using them needs this in scope too.
extern unsigned char *gwenesis_vdp_regs;
extern unsigned short gwenesis_vdp_status;
extern int hint_pending;
extern int screen_width, screen_height;

// ---- globals gwenesis expects the embedder to supply -----------------------
// ym2612.c / gwenesis_sn76489.c declare these (buffers, clocks, indices) and
// gwenesis_vdp_mem.c declares scan_line as `extern` but none of them are
// ever defined inside lib/gwenesis -- every port supplies its own storage,
// same as SMS Plus's SRAM callback or nofrendo's memory hooks elsewhere in
// this project. These MUST have C linkage (the vendored .c files are
// compiled as C and look up the plain, unmangled symbol names), so they
// live here at file scope inside this extern "C" block, not inside
// namespace genesiscore below.
#define GENESIS_AUDIO_BUF_LEN \
    (GWENESIS_AUDIO_BUFFER_LENGTH_NTSC > GWENESIS_AUDIO_BUFFER_LENGTH_PAL \
         ? GWENESIS_AUDIO_BUFFER_LENGTH_NTSC \
         : GWENESIS_AUDIO_BUFFER_LENGTH_PAL)

// PSRAM-allocated pointers (see load() below) -- ym2612.h / gwenesis_sn76489.h
// declare these as `extern TYPE *name` to match, same as ROM_DATA/M68K_RAM/
// VRAM. Internal DRAM is too tight with 3 other emulator cores resident to
// keep these ~1KB-each buffers static, even though PSRAM is technically
// slower for a buffer written every audio sample.
int16_t *gwenesis_ym2612_buffer = nullptr;
int ym2612_index = 0;
int ym2612_clock = 0;
int16 *gwenesis_sn76489_buffer = nullptr;
int sn76489_index = 0;
int sn76489_clock = 0;
int scan_line = 0;

// ---- save-state backend -----------------------------------------------
// gwenesis_savestate.h forward-declares `struct SaveState` (incomplete) and
// a tag-based Open/Get/Set API but never implements either -- like the
// buffers above, every port supplies its own. This one is a straight port
// of the reference ESP32 port's: a flat file of (28-byte key, length, raw
// bytes) records, opened once per save/load and scanned linearly by key.
// Completing the struct here (matching the header's incomplete typedef)
// keeps it the same `::SaveState` type the vendored .c files were compiled
// against -- defining a same-named but different struct inside
// namespace genesiscore instead would silently be a distinct, incompatible
// type and fail to link against these C declarations.
// Left incomplete (matching gwenesis_savestate.h's own forward declaration)
// -- nothing ever dereferences `state`, it's just an opaque token, so no
// real backing object is needed (a completed struct + static instance
// would just be 4+ bytes of DRAM spent on something never read).
static FILE *gSaveFp = nullptr;

typedef struct {
    char key[28];
    uint32_t length;
} svar_t;

SaveState *saveGwenesisStateOpenForRead(const char *fileName) {
    (void)fileName;
    return (SaveState *)1;
}

SaveState *saveGwenesisStateOpenForWrite(const char *fileName) {
    (void)fileName;
    return (SaveState *)1;
}

void saveGwenesisStateGetBuffer(SaveState *state, const char *tagName, void *buffer,
                                 int length) {
    (void)state;
    long initialPos = ftell(gSaveFp);
    bool fromStart = false;
    svar_t var;

    while (!fromStart || ftell(gSaveFp) < initialPos) {
        if (fread(&var, sizeof(svar_t), 1, gSaveFp) != 1) {
            if (!fromStart) {
                fseek(gSaveFp, 0, SEEK_SET);
                fromStart = true;
                continue;
            }
            break;
        }
        if (strncmp(var.key, tagName, sizeof(var.key)) == 0) {
            uint32_t toRead = (uint32_t)length < var.length ? (uint32_t)length : var.length;
            fread(buffer, toRead, 1, gSaveFp);
            return;
        }
        fseek(gSaveFp, var.length, SEEK_CUR);
    }
    Serial.printf("[Genesis] save-state key '%s' not found\n", tagName);
}

void saveGwenesisStateSetBuffer(SaveState *state, const char *tagName, void *buffer,
                                 int length) {
    (void)state;
    svar_t var = {{0}, (uint32_t)length};
    strncpy(var.key, tagName, sizeof(var.key) - 1);
    fwrite(&var, sizeof(var), 1, gSaveFp);
    fwrite(buffer, length, 1, gSaveFp);
}

int saveGwenesisStateGet(SaveState *state, const char *tagName) {
    int value = 0;
    saveGwenesisStateGetBuffer(state, tagName, &value, sizeof(int));
    return value;
}

void saveGwenesisStateSet(SaveState *state, const char *tagName, int value) {
    saveGwenesisStateSetBuffer(state, tagName, &value, sizeof(int));
}

// gwenesis_io.c calls this right before reading its pad-state bytes -- a
// hook for platforms that poll raw controller hardware at that exact call
// site. We already push state directly via gwenesis_io_pad_press_button()/
// release_button() in pollPad() below, so, like the reference ESP32 port,
// there is nothing to do here.
void gwenesis_io_get_buttons() {}

}  // extern "C"

namespace genesiscore {

static String gRomPath;
static bool gLoaded = false;

// ---- frame buffer (PSRAM, exactly panel-sized) -----------------------------
// gwenesis_vdp_render_line() (adapted, see gwenesis_vdp_gfx.c) writes RGB565
// straight into this buffer -- H32 games are upscaled to 320 wide and both
// 224-line (NTSC) and 240-line (PAL) content is vertically centred by the
// core itself, so unlike gb_core/sms_core there is no separate scale/blit
// step here: the buffer already matches the panel 1:1.
static uint16_t *gFrame = nullptr;

static int system_clock = 0;

// ---- save states (see the extern "C" backend above) --------------------
static String statePath() {
    int dot = gRomPath.lastIndexOf('.');
    return (dot > 0 ? gRomPath.substring(0, dot) : gRomPath) + ".st0";
}

bool saveState() {
    gSaveFp = fopen(statePath().c_str(), "wb");
    if (!gSaveFp) return false;
    gwenesis_save_state();
    fclose(gSaveFp);
    gSaveFp = nullptr;
    return true;
}

bool loadState() {
    gSaveFp = fopen(statePath().c_str(), "rb");
    if (!gSaveFp) return false;
    gwenesis_load_state();
    fclose(gSaveFp);
    gSaveFp = nullptr;
    return true;
}

// ---- input --------------------------------------------------------------
// Physical contract (same as every other core): K = primary action, F =
// secondary, E = Start. Genesis has three face buttons (A/B/C) but this
// hardware only has two dedicated action buttons, so: K -> A, F -> B, and
// Start+K -> C (most games barely use C -- Sonic's whole cast treats
// A/B/C as interchangeable jump -- so a combo for the rare game that wants
// a real third button beats permanently sacrificing Start or a d-pad key).
static bool gPadState[8] = {false};

static void pollPad() {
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

    bool startHeld = input::held(input::LOG_START);
    bool cHeld = startHeld && input::held(input::LOG_A);

    bool next[8];
    next[PAD_UP] = input::held(input::LOG_UP) && !suppressUpDown;
    next[PAD_DOWN] = input::held(input::LOG_DOWN) && !suppressUpDown;
    next[PAD_LEFT] = input::held(input::LOG_LEFT);
    next[PAD_RIGHT] = input::held(input::LOG_RIGHT);
    next[PAD_A] = input::held(input::LOG_A) && !cHeld;  // Start+K drives C instead of A
    next[PAD_B] = input::held(input::LOG_B);
    next[PAD_C] = cHeld;
    next[PAD_S] = startHeld;

    for (int i = 0; i < 8; i++) {
        if (next[i] != gPadState[i]) {
            if (next[i])
                gwenesis_io_pad_press_button(0, i);
            else
                gwenesis_io_pad_release_button(0, i);
            gPadState[i] = next[i];
        }
    }
}

// ---- API ---------------------------------------------------------------
bool load(const String &vfsPath) {
    gRomPath = vfsPath;
    gLoaded = false;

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

    if (!gFrame) gFrame = (uint16_t *)ps_malloc((size_t)SCREEN_WIDTH * SCREEN_HEIGHT * 2);
    if (!gwenesis_ym2612_buffer)
        gwenesis_ym2612_buffer = (int16_t *)ps_malloc(GENESIS_AUDIO_BUF_LEN * sizeof(int16_t));
    if (!gwenesis_sn76489_buffer)
        gwenesis_sn76489_buffer = (int16 *)ps_malloc(GENESIS_AUDIO_BUF_LEN * sizeof(int16));
    if (!gFrame || !gwenesis_ym2612_buffer || !gwenesis_sn76489_buffer) {
        free(tmp);
        return false;
    }

    // load_cartridge() copies `tmp` into its own PSRAM-allocated ROM_DATA
    // (see gwenesis_bus.c) -- this staging buffer is done right after.
    load_cartridge(tmp, (size_t)sz);
    free(tmp);

    power_on();          // m68k_init, z80_start, YM2612Init/Config, SN76489 init
    reset_emulation();   // pulse-resets 68K/Z80/YM2612/VDP (allocates VRAM),
                          // and registers the VDP's M68K interrupt-ack callback

    gwenesis_vdp_set_buffer((unsigned short *)gFrame);
    memset(gFrame, 0, (size_t)SCREEN_WIDTH * SCREEN_HEIGHT * 2);
    memset(gPadState, 0, sizeof(gPadState));

    gLoaded = true;
    Serial.printf("[Genesis] loaded rom=%ld\n", sz);
    return true;
}

// Ported from the reference frontend's run_genesis_rom(): drive the 68000 +
// Z80 + VDP one scanline at a time, matching the line-counter/VBlank/HBlank
// IRQ timing real games rely on, then flush audio to the accurate-mode
// (GWENESIS_AUDIO_ACCURATE==1, gwenesis_bus.h's default) sync point.
static void runFrame() {
    int lines_per_frame = REG1_PAL ? LINES_PER_FRAME_PAL : LINES_PER_FRAME_NTSC;
    int hint_counter = gwenesis_vdp_regs[10];

    screen_width = REG12_MODE_H40 ? 320 : 256;
    screen_height = REG1_PAL ? 240 : 224;
    gwenesis_vdp_render_config();

    system_clock = 0;
    zclk = 0;
    ym2612_clock = 0;
    ym2612_index = 0;
    sn76489_clock = 0;
    sn76489_index = 0;
    scan_line = 0;

    static const int vdp_cycles_per_line = VDP_CYCLES_PER_LINE;

    while (scan_line < lines_per_frame) {
        system_clock += vdp_cycles_per_line;

        m68k_run(system_clock);
        z80_run(system_clock);

        if (scan_line < screen_height)
            gwenesis_vdp_render_line(scan_line);

        if ((scan_line == 0) || (scan_line > screen_height))
            hint_counter = REG10_LINE_COUNTER;

        if (--hint_counter < 0) {
            if ((REG0_LINE_INTERRUPT != 0) && (scan_line <= screen_height)) {
                hint_pending = 1;
                if ((gwenesis_vdp_status & STATUS_VIRQPENDING) == 0) m68k_update_irq(4);
            }
            hint_counter = REG10_LINE_COUNTER;
        }

        scan_line++;

        if (scan_line == screen_height) {
            if (REG1_VBLANK_INTERRUPT != 0) {
                gwenesis_vdp_status |= STATUS_VIRQPENDING;
                m68k_set_irq(6);
            }
            z80_irq_line(1);
        }
        if (scan_line == (screen_height + 1)) z80_irq_line(0);
    }

    // Flush any audio owed between the last register write and frame end.
    gwenesis_SN76489_run(system_clock);
    ym2612_run(system_clock);

    // Re-base m68k's absolute cycle counter for next frame (system_clock
    // resets to 0 above, so m68k.cycles has to come back down with it).
    m68k.cycles -= system_clock;
}

static void pushAudio() {
    int n = sn76489_index > ym2612_index ? sn76489_index : ym2612_index;
    if (n <= 0) return;

    // Native rate is ~53KHz (GWENESIS_AUDIO_FREQ_NTSC); the shared audio HAL
    // runs at audio::kSampleRate (32KHz) -- nearest-neighbour decimate while
    // downmixing FM+PSG to mono, same "MAX98357A is mono anyway" call as
    // every other core in this project. PSRAM, not static: DRAM is too
    // tight with 3 other emulator cores resident.
    static const int kOutCap = 600;
    static int16_t *out = nullptr;
    if (!out) out = (int16_t *)ps_malloc(kOutCap * sizeof(int16_t));
    if (!out) return;
    int outCount = (int)((int64_t)n * audio::kSampleRate / GWENESIS_AUDIO_FREQ_NTSC);
    if (outCount > kOutCap) outCount = kOutCap;

    for (int i = 0; i < outCount; i++) {
        int srcIdx = (int)((int64_t)i * n / outCount);
        int32_t fm = srcIdx < ym2612_index ? gwenesis_ym2612_buffer[srcIdx] : 0;
        int32_t psg = srcIdx < sn76489_index ? gwenesis_sn76489_buffer[srcIdx] : 0;
        int32_t mixed = fm + psg;
        if (mixed > 32767) mixed = 32767;
        if (mixed < -32768) mixed = -32768;
        out[i] = (int16_t)mixed;
    }
    audio::pushSamples(out, outCount);
}

void run() {
    display::gfx->fillScreen(BLACK);
    input::flush();
    esp_task_wdt_add(NULL);

    for (;;) {
        uint32_t frameStart = millis();
        input::poll();

        if (input::pressed(input::LOG_BACK)) {
            esp_task_wdt_delete(NULL);
            return;
        }

        pollPad();
        runFrame();
        pushAudio();
        display::pushFrame(gFrame);

        while (millis() - frameStart < 16) taskYIELD();
        esp_task_wdt_reset();
    }
}

void teardown() {
    gLoaded = false;
}

}  // namespace genesiscore
