#pragma once

#include <Arduino.h>

// Sega Master System / Game Gear core (vendored SMS Plus, lib/smsplus).
// Same shape as gb_core.h: load a ROM, run a blocking game loop on a
// dedicated task, quicksave/quickload, clean teardown.

namespace smscore {

// Load a .sms/.gg ROM (VFS path like "/sd/roms/Game.sms") into PSRAM and
// init the core. isGameGear selects the console type (affects resolution
// crop and which system button -- Start vs Pause -- E maps to in-game).
// Returns false on failure.
bool load(const String &vfsPath, bool isGameGear);

// Quicksave/quickload -- full emulator snapshot (VDP/Z80/PSG/FM/cart SRAM),
// using SMS Plus's own state_save()/state_load(). One slot, stored as
// "<rom>.st0" next to the ROM. Triggered via Start(E)+Up / Start(E)+Down.
bool saveState();
bool loadState();

// Blocking game loop (video + audio + input; SRAM auto-saved). Exit via a
// single BACK press -> clean return to the menu (no reboot). Runs on its
// own dedicated task (see emu::runSms in emulator.cpp) -- do not call this
// directly from the Arduino loopTask.
void run();

// Free ROM/RAM (and flush the cart SRAM save).
void teardown();

}  // namespace smscore
