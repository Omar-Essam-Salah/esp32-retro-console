// nofrendo controller -> our debounced joystick HAL.
// Returns the 10-bit nofrendo layout (bit set == released), i.e. active-low.
//   bit0 up, 1 down, 2 left, 3 right, 4 select, 5 start, 6 A, 7 B, 8 X, 9 Y
// Buttons: dpad -> dpad, K -> A, F -> B, E -> Start.
//   BACK (button F's UI role) = clean exit to the menu, single press.
//   Start (button E) held ~3s -> forced hard restart (fallback if the clean
//   exit ever hangs). Start otherwise stays strictly Start -- no double-tap
//   exit layered onto it.
//   Start (E) + Up/Down -> quicksave/quickload, using nofrendo's own
//   (pre-existing) SNSS state_save()/state_load(); it reports success/
//   failure via nofrendo's on-screen GUI message, no extra feedback needed.

#include <Arduino.h>

#include <esp_task_wdt.h>

extern "C" {
#include <nes/nesstate.h>
}

#include "../hal/input.h"
#include "../sys/reboot.h"

// Clean exit from nofrendo (unwinds main_loop; no reboot).
extern "C" void nofrendo_request_exit(void);

extern "C" void controller_init() {
    // input::init() already ran in main setup(); nothing else to do here.
    // The watchdog subscription used to live here, but controller_init()
    // runs from osd_init() -- BEFORE nofrendo has read/parsed the ROM
    // (nes_insertcart(), inside internal_insert() in nofrendo.c) and before
    // the frame loop exists at all. For a bigger ROM or a slower SD read,
    // that gap alone could eat the whole watchdog window before it was ever
    // fed once, panicking mid-load on some games right as "gameplay" was
    // about to start. Subscribing lazily on the first real frame (see
    // controller_read_input() below) instead means the clock only starts
    // once the steady-state loop is actually running.
}

static void checkExit() {
    static uint32_t holdSince = 0;
    uint32_t now = millis();

    // BACK is the one, deterministic way to exit a game.
    if (input::pressed(input::LOG_BACK)) nofrendo_request_exit();

    // Holding Start for 3s is a hard-reset escape hatch in case the clean
    // unwind above ever stalls.
    bool rstNow = input::held(input::LOG_START);
    if (rstNow) {
        if (!holdSince) holdSince = now;
        if (now - holdSince >= 3000) reboot::hard();
    } else {
        holdSince = 0;
    }
}

// Returns true if Up/Down was just consumed as a quicksave/quickload tap
// (so the caller can withhold it from the real d-pad reading this frame --
// otherwise the same tap would also register as a directional press the
// instant the state is captured).
static bool checkQuickSave() {
    if (!input::held(input::LOG_START)) return false;
    if (input::pressed(input::LOG_UP)) {
        state_save();
        return true;
    }
    if (input::pressed(input::LOG_DOWN)) {
        state_load();
        return true;
    }
    return false;
}

extern "C" uint32_t controller_read_input() {
    // Subscribe on the first real frame, not at controller_init() time --
    // see the comment there. Static local is safely idempotent: this whole
    // task (and thus this function) exists for exactly one game session.
    static bool wdtSubscribed = false;
    if (!wdtSubscribed) {
        esp_task_wdt_add(NULL);
        wdtSubscribed = true;
    }

    input::poll();
    checkExit();
    bool suppressUpDown = checkQuickSave();
    esp_task_wdt_reset();  // frame's input is in -> prove we're still alive

    uint32_t pressed = 0;
    if (!suppressUpDown) {
        if (input::held(input::LOG_UP)) pressed |= (1u << 0);
        if (input::held(input::LOG_DOWN)) pressed |= (1u << 1);
    }
    if (input::held(input::LOG_LEFT)) pressed |= (1u << 2);
    if (input::held(input::LOG_RIGHT)) pressed |= (1u << 3);
    if (input::held(input::LOG_A)) pressed |= (1u << 6);     // A
    if (input::held(input::LOG_B)) pressed |= (1u << 7);     // B
    if (input::held(input::LOG_START)) pressed |= (1u << 5);     // Start
    if (input::held(input::LOG_SELECT)) pressed |= (1u << 4);  // Select
    return 0xFFFFFFFFu ^ pressed;
}
