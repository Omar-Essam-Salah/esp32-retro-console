#pragma once

// Reliable "exit game" / restart via a soft reboot. A flag in RTC memory
// (survives a soft reset) tells the next boot whether to skip the intro so
// returning to the menu is quick.

namespace reboot {

// Long-press SET+RST during a game: fast reboot straight to the menu.
void toMenu();

// Long-press SET+RST+MID: full power-cycle style restart (with intro).
void hard();

// Called once early in setup(): true if we just exited a game (skip intro).
bool consumeSkipIntro();

}  // namespace reboot
