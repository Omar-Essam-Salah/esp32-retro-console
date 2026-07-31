#pragma once

#include <Arduino.h>

// Game Boy / GBC core (Peanut-GB). Wired into the emulator router.

namespace gbcore {

// Load a .gb/.gbc ROM (VFS path like "/sd/roms/Game.gb") into PSRAM and init
// the core. Returns false on failure.
bool load(const String &vfsPath);

// Quicksave/quickload -- full emulator snapshot (CPU/PPU/timers/WRAM/VRAM +
// cart RAM), not just the battery save. One slot, stored as "<rom>.st0" next
// to the ROM. Triggered in-game via Start(E)+Up / Start(E)+Down (see run()).
bool saveState();
bool loadState();

// Blocking game loop (video + input; battery-RAM auto-saved). Exit via a
// single BACK press -> clean return to the menu (no reboot). Start stays
// strictly Start, with no exit gesture layered onto it. Runs on its own
// dedicated task (see emu::runGb in emulator.cpp) -- do not call this
// directly from the Arduino loopTask.
void run();

// Free ROM/RAM (and flush the battery save).
void teardown();

}  // namespace gbcore
