#pragma once

#include <Arduino.h>

// Sega Genesis / Mega Drive core (vendored Gwenesis, lib/gwenesis, AGPL-3.0
// -- see lib/gwenesis/LICENSE). Same shape as sms_core.h: load a ROM, run a
// blocking game loop on a dedicated task, quicksave/quickload, clean
// teardown.

namespace genesiscore {

// Load a .md/.gen/.bin ROM (VFS path like "/sd/roms/Game.md") into PSRAM and
// power on the core. Returns false on failure.
bool load(const String &vfsPath);

// Quicksave/quickload -- full emulator snapshot (68K/Z80/VDP/YM2612/PSG
// state), using a small tag-based save-state format ported from the
// reference ESP32 Gwenesis port (gwenesis itself only defines the
// SaveState API surface, not a backing store -- every embedder supplies
// its own, same as the audio output buffers below). One slot, stored as
// "<rom>.st0" next to the ROM, matching every other core in this project.
bool saveState();
bool loadState();

// Blocking game loop (video + audio + input). Exit via a single BACK press
// -> clean return to the menu. Runs on its own dedicated task (see
// emu::runGenesis in emulator.cpp) -- do not call this directly from the
// Arduino loopTask.
void run();

// Free ROM/RAM.
void teardown();

}  // namespace genesiscore
