#pragma once

#include <Arduino.h>

// MAX98357A over I2S. A FreeRTOS task pinned to core 0 drains a lock-free
// ring buffer into the I2S DMA, so audio never stalls the game loop (core 1).

namespace audio {

static const uint32_t kSampleRate = 32000;  // NES APU-friendly rate

// Starts I2S and the core-0 feeder task
bool init();

// Push mono 16-bit samples from the emulator (core 1). Non-blocking:
// returns the number of samples actually accepted.
size_t pushSamples(const int16_t *samples, size_t count);

// Simple square-wave beep for the boot self-test / menu feedback
void beep(uint16_t freqHz, uint16_t durationMs);

// Master volume 0..100 (applied by the I2S feeder). Persists in RAM only.
void setVolume(uint8_t vol);
uint8_t getVolume();

}  // namespace audio
