// nofrendo audio -> our I2S HAL ring buffer (drained by the core-0 feeder).
// nofrendo produces mono int16 at our sample rate; we just push it.

extern "C" {
#include <nes/nes.h>
}

#include <Arduino.h>

#include "../hal/audio.h"

#define FRAG 64

static void (*audio_cb)(void *buffer, int length) = nullptr;
static int16_t *audio_frame = nullptr;

extern "C" int osd_init_sound() {
    audio_frame = (int16_t *)malloc(sizeof(int16_t) * FRAG);
    audio_cb = nullptr;
    return audio_frame ? 0 : -1;
}

extern "C" void osd_stopsound() { audio_cb = nullptr; }

extern "C" void osd_setsound(void (*playfunc)(void *buffer, int length)) {
    audio_cb = playfunc;
}

extern "C" void osd_getsoundinfo(sndinfo_t *info) {
    info->sample_rate = audio::kSampleRate;
    info->bps = 16;
}

// Called once per emulated video frame from custom_blit(): generate a frame's
// worth of audio and hand it to the HAL ring buffer (non-blocking).
extern "C" void do_audio_frame() {
    if (!audio_cb) return;
    int left = (int)audio::kSampleRate / NES_REFRESH_RATE;
    while (left > 0) {
        int n = left < FRAG ? left : FRAG;
        audio_cb(audio_frame, n);
        audio::pushSamples(audio_frame, n);
        left -= n;
    }
}
