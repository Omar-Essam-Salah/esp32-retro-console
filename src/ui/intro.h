#pragma once

#include <Arduino.h>

// Animated boot intro: studio card ("<NAME> presents"), animated title, and
// a live self-test readout. Runs once at boot on core 1.

namespace intro {

// Change this to set the name shown in the intro.
static const char *kAuthorName = "OMAR ESSAM";

// Plays the full animated sequence. Pass the boot self-test results so the
// intro can show them as a retro POST screen.
void play(bool sdOk, bool audioOk, bool psramOk);

// Quick branded transition shown when returning to the menu from a game
// (the "signature"). ~0.4s, flicker-free.
void signature();

}  // namespace intro
