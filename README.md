# Retro Gaming Console (ESP32-S3)

A handheld, multi-system retro game console built from scratch — custom hardware
(ESP32-S3 + colour TFT + I2S amplifier + joystick) with firmware that boots to an
SD-card ROM browser and runs games through per-system emulator cores.

![Retro Gaming Console — the hardware](hardware.jpeg)

Licensed under the [MIT License](LICENSE). Bundled emulator cores and homebrew
ROMs keep their own licenses — see [NOTICES.md](NOTICES.md).

## Features

- Boot flow: splash → hardware self-test → ROM browser → game.
- **SD-card ROM browser** with joystick navigation.
- **Multi-system** emulator seams: NES, Game Boy / Color, Sega Master System,
  Sega Mega Drive — cores under `lib/` (`nofrendo`, `peanut_gb`, `smsplus`,
  `gwenesis`).
- **I2S audio** (MAX98357A) with a ring buffer + feeder task pinned to core 0.
- **Wi-Fi ROM upload**: the device raises its own access point and serves a small
  web page so you can drop ROMs straight onto the SD card.
- Debounced 5-way joystick + SET/RST buttons (active-low, internal pull-ups).
- Written for the ESP32-S3's PSRAM (framebuffer + ROM live in `ps_malloc`).

## Hardware (bill of materials)

| Part | Notes |
|---|---|
| **ESP32-S3** | dual-core 240 MHz, 8 MB octal PSRAM |
| **2.8" TFT, 320×240, SPI** | ILI9341 / ST7789 |
| **MAX98357A** | I2S mono DAC + amplifier (3 W) |
| **5-way joystick + 2 buttons** | UP/DOWN/LEFT/RIGHT/MID + SET/RST |
| **microSD module** (HW-125) | FAT32, holds the ROMs |

## Wiring / pin mapping

**TFT display — SPI (FSPI)**: CS→GPIO10 · RST→GPIO9 · SCK→GPIO12 · MOSI→GPIO11 · D/C→GPIO8 · 3V3 · GND
**microSD — SPI (HSPI)**: CS→GPIO4 · SCK→GPIO5 · MOSI→GPIO6 · MISO→GPIO7 · VCC→5V · GND
**MAX98357A — I2S**: BCLK→GPIO17 · LRC→GPIO18 · DIN→GPIO21 · VIN→5V · GND
**Buttons (INPUT_PULLUP, active-LOW, COM→GND)**: UP→1 · DOWN→2 · LEFT→42 · RIGHT→41 · MID→40 · SET→38 · RST→39

> Full spec — unusable GPIOs, PSRAM memory type, amp GAIN options, and display
> diagnostics — is in **[HARDWARE.md](HARDWARE.md)**.

## Build & flash (PlatformIO)

```
pio run                # build
pio run -t upload      # flash (921600 baud)
pio device monitor     # serial log @ 115200
```

Arduino IDE alternative: board **ESP32S3 Dev Module**, partition scheme
**Huge APP (3MB No OTA)**, PSRAM **enabled**, install **GFX Library for Arduino**
(moononournation) via the Library Manager.

## SD card setup

Format FAT32, create a `/roms` folder, and drop your `.nes` / `.gb` files in it.
A few freely-distributable homebrew ROMs are included under `games_legal/`.

## Project layout

```
src/
  main.cpp            Boot flow: splash -> ROM menu -> game
  config/pins.h       All GPIO assignments (single source of truth)
  hal/display.*       TFT driver (SPI / parallel), framebuffer push
  hal/input.*         Debounced joystick/buttons, INPUT_PULLUP active-low
  hal/audio.*         I2S + ring buffer, feeder task pinned to core 0
  hal/sdcard.*        SD in SPI mode on a dedicated bus
  net/wifi_upload.*   SoftAP + web page to upload ROMs to the SD
  ui/menu.*, settings.*, intro.*   ROM browser + UI
  emu/*               Per-system cores seam (NES/GB/SMS/Genesis)
lib/                  Third-party emulator cores (see NOTICES.md)
games_legal/          Freely-distributable homebrew ROMs
```

## Status

- [x] Display, SD, audio, input bring-up + boot self-test splash
- [x] ROM browser menu with joystick navigation
- [x] ROM loading into PSRAM with header validation
- [x] Wi-Fi ROM upload (SoftAP + web page)
- [ ] Emulator cores fully integrated & tuned — work in progress

## Integrating the NES core (the seam)

`src/emu/emulator.cpp` is the seam. The `run()` loop already has the frame
skeleton; a core needs three hookups, all provided by the HAL:

1. **Video**: core renders a 256×240 frame → scale/center to 320×240 RGB565 →
   `display::pushFrame(fb)` (framebuffer via `ps_malloc`).
2. **Audio**: APU output → `audio::pushSamples(buf, n)` (non-blocking; the core-0
   feeder task drains it into I2S DMA).
3. **Input**: `input::heldMask()` → controller bits.

Keep hot paths in `IRAM_ATTR` and run the core from `emu::run()` on core 1.

---

## How this was built — an honest note

Most of this project was built through **"vibe coding"** — iterative, AI-assisted
development (pairing with an AI coding assistant) rather than everything written by
hand from scratch. I chose and wired the real hardware, made the design decisions,
tested on actual components, and drove the direction; the assistant helped generate
and refactor much of the firmware. It's shared openly as documentation of the work
and for anyone who wants to learn from or build on it. 🤍
