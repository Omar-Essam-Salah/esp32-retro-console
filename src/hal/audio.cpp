#include "audio.h"

#include <driver/i2s.h>

#include "../config/pins.h"

namespace audio {

// Ring buffer between the emulator (producer, core 1) and the I2S feeder
// task (consumer, core 0). Single producer / single consumer, index-based,
// so no locks are needed.
// 4096 @ 32kHz is ~128ms of buffering -- plenty of slack for a game console
// pipeline, and DRAM is tight with 4 emulator cores + the real I2S driver
// (vs. the old sigma-delta stand-in) now resident.
static const size_t kRingSize = 4096;  // samples (power of two)
static int16_t ring[kRingSize];
static volatile size_t ringHead = 0;  // write index (producer)
static volatile size_t ringTail = 0;  // read index (consumer)

static inline size_t ringAvailable() {
    return (ringHead - ringTail) & (kRingSize - 1);
}
static inline size_t ringFree() { return kRingSize - 1 - ringAvailable(); }

static volatile uint8_t masterVol = 100;

static const i2s_port_t kI2SPort = I2S_NUM_0;

static void feederTask(void *param) {
    // Interleaved stereo, L==R (see the channel_format comment in init()).
    static int16_t buf[256 * 2];
    for (;;) {
        size_t n = ringAvailable();
        size_t written;
        if (n == 0) {
            // Underrun: push a small chunk of silence rather than spinning,
            // so the DMA buffer never starves (which pops/clicks the amp).
            memset(buf, 0, 64 * 2 * sizeof(int16_t));
            i2s_write(kI2SPort, buf, 64 * 2 * sizeof(int16_t), &written, portMAX_DELAY);
            continue;
        }
        if (n > 256) n = 256;
        uint8_t v = masterVol;
        for (size_t i = 0; i < n; i++) {
            int32_t s = ring[(ringTail + i) & (kRingSize - 1)];
            int16_t sample = (int16_t)(s * v / 100);
            buf[i * 2] = sample;
            buf[i * 2 + 1] = sample;
        }
        ringTail = (ringTail + n) & (kRingSize - 1);
        // Blocks until the DMA buffer has room -- this alone paces output,
        // no manual delay() needed (unlike the old sigma-delta polling loop).
        i2s_write(kI2SPort, buf, n * 2 * sizeof(int16_t), &written, portMAX_DELAY);
    }
}

bool init() {
    i2s_config_t cfg = {};
    cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    cfg.sample_rate = kSampleRate;
    cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    // Duplicate mono onto both L and R: with SD/GAIN left floating (this
    // project's default wiring), some MAX98357A boards default to a
    // (Left+Right)/2 average output rather than Left-only -- sending real
    // audio on just one slot then halves the output. Matching L==R gives
    // full amplitude regardless of which channel-select mode the board
    // actually lands in.
    cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = (i2s_comm_format_t)I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count = 6;
    cfg.dma_buf_len = 256;
    cfg.use_apll = false;

    if (i2s_driver_install(kI2SPort, &cfg, 0, nullptr) != ESP_OK) {
        Serial.println("[audio] I2S driver install failed");
        return false;
    }

    i2s_pin_config_t pinCfg = {};
    pinCfg.bck_io_num = PIN_I2S_BCLK;
    pinCfg.ws_io_num = PIN_I2S_LRC;
    pinCfg.data_out_num = PIN_I2S_DIN;
    pinCfg.data_in_num = I2S_PIN_NO_CHANGE;

    if (i2s_set_pin(kI2SPort, &pinCfg) != ESP_OK) {
        Serial.println("[audio] I2S set pin failed");
        return false;
    }

    // Audio consumer lives on core 0, per the project convention
    xTaskCreatePinnedToCore(feederTask, "audio_feed", 4096, nullptr,
                            configMAX_PRIORITIES - 2, nullptr, 0);
    return true;
}

size_t pushSamples(const int16_t *samples, size_t count) {
    size_t space = ringFree();
    if (count > space) count = space;
    for (size_t i = 0; i < count; i++) {
        ring[(ringHead + i) & (kRingSize - 1)] = samples[i];
    }
    ringHead = (ringHead + count) & (kRingSize - 1);
    return count;
}

void setVolume(uint8_t vol) { masterVol = vol > 100 ? 100 : vol; }
uint8_t getVolume() { return masterVol; }

void beep(uint16_t freqHz, uint16_t durationMs) {
    // Generate a square wave directly into the ring buffer
    uint32_t total = (uint32_t)kSampleRate * durationMs / 1000;
    uint32_t halfPeriod = kSampleRate / (freqHz * 2);
    if (halfPeriod == 0) halfPeriod = 1;

    int16_t level = 6000;  // modest volume
    uint32_t phase = 0;
    while (total > 0) {
        int16_t buf[128];
        size_t n = total > 128 ? 128 : total;
        for (size_t i = 0; i < n; i++) {
            buf[i] = ((phase / halfPeriod) & 1) ? level : -level;
            phase++;
        }
        size_t accepted = pushSamples(buf, n);
        total -= accepted ? accepted : n;  // drop if buffer is full
        if (accepted < n) {
            taskYIELD();  // let the feeder drain, no delay()
        }
    }
}

}  // namespace audio
