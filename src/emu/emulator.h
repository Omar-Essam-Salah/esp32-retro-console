#pragma once

#include <Arduino.h>

// Dynamic emulator router. loadRom() inspects the file extension and selects
// the matching core (NES = nofrendo, GB/GBC = gnuboy stub). run() drives the
// active core; teardown() frees that core's PSRAM before switching titles.

namespace emu {

enum Core { CORE_NONE, CORE_NES, CORE_GB, CORE_SMS, CORE_GENESIS };

// Select a core from the extension and prepare the ROM. Returns false if the
// file is unsupported / invalid / the core isn't linked yet.
bool loadRom(const String &path);

// Run the currently selected core (blocks; exit via the in-game combo).
void run();

// Free all resources/PSRAM owned by the active core, then reset to CORE_NONE.
void teardown();

// Which core is currently selected.
Core active();

}  // namespace emu
