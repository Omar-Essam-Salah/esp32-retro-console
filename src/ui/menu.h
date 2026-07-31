#pragma once

#include <Arduino.h>

// Hierarchical file-browser menu. Shows one directory at a time (folders
// first, then ROMs), remembers its exact location across settings/game
// returns, and scales to thousands of entries via PSRAM.

namespace menu {

enum Action { ACT_NONE, ACT_LAUNCH, ACT_SETTINGS };

// Enter (or re-enter) the browser. The first call after boot restores the
// last location from RTC (so returning from a game keeps your place);
// later calls in the same session keep the live state.
void enter();

// One tick. On ACT_LAUNCH, outPath holds the full ROM path (e.g.
// "/roms/A/Game.nes"). SET opens settings.
Action update(String &outPath);

}  // namespace menu
