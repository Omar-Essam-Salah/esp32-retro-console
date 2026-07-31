# Project: Retro Gaming Console (ESP32-S3)

## Overview
Handheld retro gaming console built from scratch using ESP32-S3 and off-the-shelf modules.
Target: NES / GameBoy emulation with sound and SD card game storage.

---

## Hardware

### Main MCU
- **ESP32-S3** — dual-core 240MHz, 512KB SRAM, supports 8-bit parallel LCD via LCD_CAM peripheral

### Display (current: SPI module)
- **UGE 2.8" Color TFT Module, 320×240, 3.3V, SPI** — driver **ST7789** (the
  module offers ILI9341/ST7789 silkscreen options; this build uses **ST7789** —
  set `DISPLAY_DRIVER_ST7789` in `pins.h`). 7 pins: GND, 3V3, CS, RST, SCK, MOSI,
  D/C (write-only, no MISO). Non-IPS (`ips=false`).
- Runs on the **FSPI** host via `Arduino_ESP32SPI`; SD uses HSPI (no conflict).
- (Old display was a 2.4" 8-bit parallel ST7789 shield — replaced.)

### Audio
- **MAX98357A** — I2S DAC + amplifier (3W mono)

### Input
- **5-way joystick module** — pins: COM, UP, DWN, LET, RHT, MID
- Extra buttons: SET (green), RST (yellow)

### Other available modules (not used in this project unless needed)
- ESP8266, ESP32-C3, ESP WROOM, Arduino UNO
- RC522 (RFID), IR TX/RX, Sub-GHz TX/RX
- BLE module (old Arduino type)
- OLED 0.96" ST7735S (80×60 color)
- M5StickC Plus 2
- HW-125 SD card module (backup)

---

## Pin Mapping (SPI display build)

### TFT Display — UGE 2.8" SPI (FSPI host)
| Module Pin | ESP32-S3 GPIO |
|------------|--------------|
| GND        | GND          |
| 3V3        | 3V3          |
| CS         | GPIO 10      |
| RST        | GPIO 9       |
| SCK        | GPIO 12      |
| MOSI       | GPIO 11      |
| D/C        | GPIO 8       |

### SD Card — HW-125 module (HSPI host)
| SD Pin  | ESP32-S3 GPIO |
|---------|--------------|
| CS      | GPIO 4       |
| SCK     | GPIO 5       |
| MOSI    | GPIO 6       |
| MISO    | GPIO 7       |
| VCC     | 5V (regulator needs it) |
| GND     | GND          |

### MAX98357A (I2S Audio)
| MAX98357A Pin | ESP32-S3 GPIO |
|---------------|--------------|
| BCLK          | GPIO 17      |
| LRC (WS)      | GPIO 18      |
| DIN           | GPIO 21      |
| GND           | GND          |
| VIN           | 5V           |

### Joystick & Buttons
| Button | ESP32-S3 GPIO |
|--------|--------------|
| UP     | GPIO 1       |
| DOWN   | GPIO 2       |
| LEFT   | GPIO 42      |
| RIGHT  | GPIO 41      |
| MID    | GPIO 40      |
| SET    | GPIO 38      |
| RST    | GPIO 39      |
| COM    | GND          |

> All button pins: INPUT_PULLUP, active LOW
> ⚠️ GPIO 35/36/37 are NOT usable on this board — the chip has embedded
> 8MB octal PSRAM (AP_3v3) which claims them internally.

---

## Framework & Libraries

- **Framework**: Arduino (via arduino-esp32)
- **Display library**: `Arduino_GFX` (supports ESP32-S3 I8080 8-bit parallel)
- **Audio**: `ESP32-audioI2S` or `driver/i2s.h` directly
- **SD**: `SD.h` (SPI mode)
- **Emulation**: NES — `nofrendo` port or `espboy` fork

---

## Code Conventions

- Language: C++ (Arduino style)
- Comments: English
- Keep ISR routines minimal
- Use `IRAM_ATTR` for time-critical functions
- Avoid `delay()` — use `millis()` or FreeRTOS tasks
- Audio and display should run on separate cores when possible
  - Core 0: Audio (I2S DMA)
  - Core 1: Game loop + display

---

## Build Environment

- Arduino IDE 2.x or PlatformIO
- Board: `ESP32S3 Dev Module`
- Partition scheme: `Huge APP (3MB No OTA)`
- PSRAM: Enabled (if board has it)
- Upload speed: 921600

---

## Notes

- LCD_RD on GPIO 47, driven HIGH by firmware (write-only mode). Bonus: allows
  GRAM/ID readback for diagnostics (see DISPLAY_ID_DIAG / DISPLAY_BB_DIAG)
- PSRAM: embedded 8MB octal — `board_build.arduino.memory_type = qio_opi` required
- SD and display share different buses (SD = SPI, LCD = I8080 parallel) — no conflict
- Pull all button pins HIGH internally (INPUT_PULLUP), connect to GND when pressed
- MAX98357A GAIN pin: float = 15dB, GND = 12dB, 100K to 3.3V = 18dB