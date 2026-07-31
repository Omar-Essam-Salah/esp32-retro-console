#pragma once

#include <Arduino.h>

namespace input {

// Represents the physical buttons on the hardware.
enum PhysicalButton : uint8_t {
    PHY_UP = 0,    // Joystick axis, tilted Up
    PHY_DOWN,      // Joystick axis, tilted Down
    PHY_LEFT,      // Joystick axis, tilted Left
    PHY_RIGHT,     // Joystick axis, tilted Right
    PHY_A,         // Shield Button 'A'
    PHY_B,         // Shield Button 'B'
    PHY_C,         // Shield Button 'C'
    PHY_D,         // Shield Button 'D'
    PHY_E,         // Shield Button 'E' (Menu/Pause, also GB Start in-game)
    PHY_F,         // Shield Button 'F' (Back, also GB B in-game)
    PHY_K,         // Joystick center click (Confirm, also GB A in-game)
    PHY_NONE,      // Represents no button, for unmapping
    PHY_COUNT
};

// Represents the logical actions the emulators and UI will use.
enum LogicalButton : uint8_t {
    LOG_UP = 0,
    LOG_DOWN,
    LOG_LEFT,
    LOG_RIGHT,
    LOG_A,         // Primary action (e.g., NES 'A')
    LOG_B,         // Secondary action (e.g., NES 'B')
    LOG_START,
    LOG_SELECT,
    LOG_BACK,      // Go back in UI, or special function in-game
    LOG_MENU,      // Open settings/system menu
    LOG_COUNT
};

void init();

// Call once per frame / menu tick
void poll();

// Drop any queued (unconsumed) press edges, and briefly suppress the analog
// stick's axes too. Call this when switching screens (menu <-> settings <->
// game) so a button pressed in the old context can't resurface as a phantom
// press() in the new one, and a fresh screen's first poll() can't misread
// analog settling noise as a direction.
void flush();

// State of logical buttons
bool held(LogicalButton b);
bool pressed(LogicalButton b);

// Raw physical-button state, bypassing the logical mapping entirely. Used
// by the button-mapping settings screen: its own navigation deliberately
// does NOT go through the user's (possibly still-being-edited) custom
// mapping, so a bad remap can never lock someone out of the remap screen
// itself.
bool rawHeld(PhysicalButton p);
bool rawPressed(PhysicalButton p);
// Returns the first physical input (a button OR an analog direction) with a
// fresh press edge, or PHY_NONE if none -- for "press a button to assign".
// Mapping a logical action onto an analog direction is allowed (the user
// asked for it), but note it stacks: that direction keeps steering as
// normal *and* now also fires the newly-assigned action every time, since
// LOG_UP/DOWN/LEFT/RIGHT read the analog axes unconditionally regardless of
// g_mapping (see poll()).
PhysicalButton anyRawPressed();

// Which physical button currently drives a logical action.
PhysicalButton getMapping(LogicalButton b);
// Reassign one logical action to a different physical button and persist
// it immediately (survives reboot). Multiple logical actions may point at
// the same physical button (that's already how the factory defaults work:
// E is both Menu and Start, F is both Back and B).
void setMapping(LogicalButton b, PhysicalButton p);
// Restore the factory mapping and persist that too.
void resetMapping();

const char* getPhysicalButtonName(PhysicalButton btn);
const char* getLogicalButtonName(LogicalButton btn);

}  // namespace input
