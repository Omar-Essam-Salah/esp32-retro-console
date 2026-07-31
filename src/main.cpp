// Retro Gaming Console — ESP32-S3
// Boot flow: init hardware -> self-test splash -> ROM menu -> emulator.
// Core 0: audio feeder task (started by audio::init)
// Core 1: this Arduino loop (menu + game loop + display)

#include <Arduino.h>

#ifdef GPIO_DIAG
// ---------------------------------------------------------------------------
// GPIO health test for pins 15 & 16 (temporary diag). Two parts:
//  (A) self-test: internal pull-down vs pull-up read -> input buffer health
//  (B) loopback: jumper GPIO15<->GPIO16, drive one and read the other, both
//      directions -> proves each pad's output driver + input + external
//      connectivity actually work.
// ---------------------------------------------------------------------------
#include "config/pins.h"

// Loopback-test the two suspect pins with ONE jumper GPIO15 <-> GPIO16.
// Nothing else needs to be unplugged (the SCK wire on 16 goes to a high-Z
// module input that doesn't disturb the test).
static const uint8_t PAIRS[1][2] = {{15, 16}};

// Drive `drv` to `level`, read `rcv` with the OPPOSITE internal pull so a
// broken wire/pad shows up immediately. Returns the received bit.
static uint8_t driveRead(uint8_t drv, uint8_t rcv, uint8_t level) {
    pinMode(rcv, level ? INPUT_PULLDOWN : INPUT_PULLUP);
    pinMode(drv, OUTPUT);
    digitalWrite(drv, level);
    delayMicroseconds(100);
    uint8_t v = digitalRead(rcv);
    pinMode(drv, INPUT);
    return v;
}

static bool testPair(uint8_t a, uint8_t b, bool &a2b, bool &b2a) {
    a2b = (driveRead(a, b, 1) == 1) && (driveRead(a, b, 0) == 0);
    b2a = (driveRead(b, a, 1) == 1) && (driveRead(b, a, 0) == 0);
    return a2b && b2a;
}

void setup() {
    Serial.begin(115200);
    delay(300);
}

void loop() {
    Serial.println("== GPIO-DIAG (one jumper GPIO15<->GPIO16) ==");
    for (uint8_t p = 0; p < 1; p++) {
        uint8_t a = PAIRS[p][0], b = PAIRS[p][1];
        bool a2b, b2a;
        bool ok = testPair(a, b, a2b, b2a);
        Serial.printf("  GPIO%d<->GPIO%d : %s  (%d->%d:%s  %d->%d:%s)\n", a, b,
                      ok ? "BOTH OK" : "PROBLEM", a, b, a2b ? "ok" : "FAIL", b,
                      a, b2a ? "ok" : "FAIL");
        if (!a2b && !b2a)
            Serial.printf("     -> no link: jumper %d<->%d missing, or a pad is dead\n", a, b);
        else if (!a2b)
            Serial.printf("     -> GPIO%d can't drive (its pad may be broken)\n", a);
        else if (!b2a)
            Serial.printf("     -> GPIO%d can't drive (its pad may be broken)\n", b);
    }
    delay(2000);
}

#elif defined(SD_DIAG)
// ---------------------------------------------------------------------------
// Low-level SD-in-SPI-mode probe (temporary diag). Bit-bangs CMD0/CMD8 at a
// slow clock and prints the raw responses, so we can tell "card never
// answers" (wiring) apart from "answers but library fails" (software).
// Pins per hardware notes: SS=13, DI/MOSI=14, DO/MISO=15, SCK=16.
// ---------------------------------------------------------------------------
#include "config/pins.h"

static uint8_t sdByte(uint8_t out) {
    uint8_t in = 0;
    for (int8_t i = 7; i >= 0; i--) {
        digitalWrite(PIN_SD_MOSI, (out >> i) & 1);
        delayMicroseconds(3);  // ~150kHz SCK - SD init must be <400kHz
        digitalWrite(PIN_SD_SCK, HIGH);
        delayMicroseconds(3);
        in = (in << 1) | (digitalRead(PIN_SD_MISO) & 1);
        digitalWrite(PIN_SD_SCK, LOW);
    }
    return in;
}

static uint8_t sdCmd(uint8_t cmd, uint32_t arg, uint8_t crc, uint8_t *extra) {
    sdByte(0xFF);
    sdByte(0x40 | cmd);
    sdByte(arg >> 24);
    sdByte(arg >> 16);
    sdByte(arg >> 8);
    sdByte(arg);
    sdByte(crc);
    uint8_t r = 0xFF;
    for (uint8_t i = 0; i < 10; i++) {
        r = sdByte(0xFF);
        if (!(r & 0x80)) break;
    }
    if (extra) {  // read 4 trailing bytes (R7 for CMD8)
        for (uint8_t i = 0; i < 4; i++) extra[i] = sdByte(0xFF);
    }
    return r;
}

void setup() {
    Serial.begin(115200);
    delay(300);
    pinMode(PIN_SD_SS, OUTPUT);
    pinMode(PIN_SD_MOSI, OUTPUT);
    pinMode(PIN_SD_SCK, OUTPUT);
    pinMode(PIN_SD_MISO, INPUT_PULLUP);  // SPI-mode SD wants MISO pulled up
    digitalWrite(PIN_SD_SS, HIGH);
    digitalWrite(PIN_SD_MOSI, HIGH);
    digitalWrite(PIN_SD_SCK, LOW);
}

void loop() {
    // First: is anything even connected to the MISO line? Drive it with our
    // internal pull-down then pull-up. If the reading just follows our own
    // resistor (pd=0, pu=1) the line is floating = MISO wire not reaching a
    // powered card. If pd stays 1, a card's own pull-up is holding it high
    // (MISO connected + card powered).
    pinMode(PIN_SD_MISO, INPUT_PULLDOWN);
    delayMicroseconds(50);
    uint8_t misoPd = digitalRead(PIN_SD_MISO);
    pinMode(PIN_SD_MISO, INPUT_PULLUP);
    delayMicroseconds(50);
    uint8_t misoPu = digitalRead(PIN_SD_MISO);

    // Idle bus: with CS high a present card releases DO -> reads should be FF.
    digitalWrite(PIN_SD_SS, HIGH);
    uint8_t idle = 0;
    for (uint8_t i = 0; i < 8; i++) idle = sdByte(0xFF);  // 64 warm-up clocks
    delay(1);
    for (uint8_t i = 0; i < 4; i++) sdByte(0xFF);

    digitalWrite(PIN_SD_SS, LOW);
    uint8_t r0 = sdCmd(0, 0x00000000, 0x95, nullptr);  // CMD0 -> expect 0x01
    uint8_t r8ex[4] = {0, 0, 0, 0};
    uint8_t r8 = sdCmd(8, 0x000001AA, 0x87, r8ex);  // CMD8 -> R7, echoes 01 AA
    digitalWrite(PIN_SD_SS, HIGH);
    sdByte(0xFF);

    Serial.printf(
        "SD-DIAG MISO[pd=%d pu=%d]  CMD0=%02X (want 01)  CMD8=%02X "
        "echo=%02X%02X%02X%02X (want 000001AA)\n",
        misoPd, misoPu, r0, r8, r8ex[0], r8ex[1], r8ex[2], r8ex[3]);

    if (r0 == 0x01)
        Serial.println("  -> CARD RESPONDS! wiring OK; SD library issue - will fix SPI host");
    else if (misoPd == 0 && misoPu == 1)
        Serial.println("  -> MISO FLOATING: the DO/MISO->GPIO15 wire isn't reaching a powered card. "
                       "Check that wire AND that the card slot has 3.3V. Most common fix: DI<->DO swapped (14<->15).");
    else if (misoPd == 1)
        Serial.println("  -> MISO held high externally (card powered & connected) but no CMD reply: "
                       "check SCK(16), MOSI/DI(14), CS(13) wiring.");

    delay(2000);
}

#elif defined(DISPLAY_ID_DIAG)
// ---------------------------------------------------------------------------
// Panel ID reader (temporary diag). Requires LCD_RD moved from 3.3V to
// GPIO 47. Bit-bangs the 8080 bus and reads the controller ID registers
// every 3s, printing them to serial. delay() is fine here — throwaway code.
// ---------------------------------------------------------------------------
#include "config/pins.h"

#define PIN_LCD_RD 47

static const uint8_t kD[8] = {PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3,
                              PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7};

static void busOut() {
    for (uint8_t i = 0; i < 8; i++) pinMode(kD[i], OUTPUT);
}
static void busIn() {
    for (uint8_t i = 0; i < 8; i++) pinMode(kD[i], INPUT);
}
static void wr8(uint8_t v) {
    for (uint8_t i = 0; i < 8; i++) digitalWrite(kD[i], (v >> i) & 1);
    digitalWrite(PIN_LCD_WR, LOW);
    delayMicroseconds(1);
    digitalWrite(PIN_LCD_WR, HIGH);
    delayMicroseconds(1);
}
static void cmd8(uint8_t c) {
    busOut();
    digitalWrite(PIN_LCD_RS, LOW);  // command
    wr8(c);
    digitalWrite(PIN_LCD_RS, HIGH);  // back to data
}
static uint8_t rd8() {
    digitalWrite(PIN_LCD_RD, LOW);
    delayMicroseconds(2);
    uint8_t v = 0;
    for (uint8_t i = 0; i < 8; i++) v |= (uint8_t)digitalRead(kD[i]) << i;
    digitalWrite(PIN_LCD_RD, HIGH);
    delayMicroseconds(2);
    return v;
}
static void panelReset() {
    digitalWrite(PIN_LCD_RST, HIGH);
    delay(10);
    digitalWrite(PIN_LCD_RST, LOW);
    delay(20);
    digitalWrite(PIN_LCD_RST, HIGH);
    delay(150);
}

void setup() {
    Serial.begin(115200);
    pinMode(PIN_LCD_RS, OUTPUT);
    pinMode(PIN_LCD_WR, OUTPUT);
    pinMode(PIN_LCD_CS, OUTPUT);
    pinMode(PIN_LCD_RST, OUTPUT);
    pinMode(PIN_LCD_RD, OUTPUT);
    digitalWrite(PIN_LCD_WR, HIGH);
    digitalWrite(PIN_LCD_RD, HIGH);
    digitalWrite(PIN_LCD_RS, HIGH);
    digitalWrite(PIN_LCD_CS, LOW);  // keep panel selected
}

void loop() {
    panelReset();

    // RDDID (0x04): ST7789 -> 85 85 52
    cmd8(0x04);
    busIn();
    rd8();  // dummy
    uint8_t a1 = rd8(), a2 = rd8(), a3 = rd8();

    // ID4 (0xD3): ILI9341 -> 00 93 41, ST7796 -> 00 77 96, ILI9488 -> 00 94 88
    cmd8(0xD3);
    busIn();
    rd8();  // dummy
    uint8_t b1 = rd8(), b2 = rd8(), b3 = rd8();

    // Display status (0x09): any non-00/FF pattern proves the bus works
    cmd8(0x09);
    busIn();
    rd8();  // dummy
    uint8_t s1 = rd8(), s2 = rd8(), s3 = rd8(), s4 = rd8();

    // Old-style register 0x00 (16-bit controllers: ILI9325 -> 93 25, etc.)
    cmd8(0x00);
    busIn();
    uint8_t r1 = rd8(), r2 = rd8();

    Serial.printf(
        "PANEL-ID rddid(04)=%02X %02X %02X  id4(D3)=%02X %02X %02X  "
        "status(09)=%02X %02X %02X %02X  reg00=%02X %02X\n",
        a1, a2, a3, b1, b2, b3, s1, s2, s3, s4, r1, r2);

    delay(3000);
}

#elif defined(DISPLAY_BB_DIAG)
// ---------------------------------------------------------------------------
// Bit-bang ST7789 test (temporary diag). Panel ID read confirmed ST7789 and
// working wiring; this initializes the panel by bit-banging the 8080 bus
// (known-good path) and cycles RED/GREEN/BLUE, then tries the fast LCD_CAM
// path with MAGENTA. Watch which colors appear. delay() ok — throwaway code.
// ---------------------------------------------------------------------------
#include <Arduino_GFX_Library.h>

#include "config/pins.h"

#define PIN_LCD_RD 47

static const uint8_t kD[8] = {PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3,
                              PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7};

static void bbPins() {
    for (uint8_t i = 0; i < 8; i++) pinMode(kD[i], OUTPUT);
    pinMode(PIN_LCD_RS, OUTPUT);
    pinMode(PIN_LCD_WR, OUTPUT);
    pinMode(PIN_LCD_CS, OUTPUT);
    pinMode(PIN_LCD_RST, OUTPUT);
    pinMode(PIN_LCD_RD, OUTPUT);
    digitalWrite(PIN_LCD_WR, HIGH);
    digitalWrite(PIN_LCD_RD, HIGH);
    digitalWrite(PIN_LCD_RS, HIGH);
    digitalWrite(PIN_LCD_CS, LOW);
}
static void wr8(uint8_t v) {
    for (uint8_t i = 0; i < 8; i++) digitalWrite(kD[i], (v >> i) & 1);
    digitalWrite(PIN_LCD_WR, LOW);
    digitalWrite(PIN_LCD_WR, HIGH);
}
static void cmd8(uint8_t c) {
    digitalWrite(PIN_LCD_RS, LOW);
    wr8(c);
    digitalWrite(PIN_LCD_RS, HIGH);
}
static void busIn() {
    for (uint8_t i = 0; i < 8; i++) pinMode(kD[i], INPUT);
}
static void busOut() {
    for (uint8_t i = 0; i < 8; i++) pinMode(kD[i], OUTPUT);
}
static uint8_t rd8() {
    digitalWrite(PIN_LCD_RD, LOW);
    delayMicroseconds(2);
    uint8_t v = 0;
    for (uint8_t i = 0; i < 8; i++) v |= (uint8_t)digitalRead(kD[i]) << i;
    digitalWrite(PIN_LCD_RD, HIGH);
    delayMicroseconds(2);
    return v;
}
static void bbInit() {
    digitalWrite(PIN_LCD_RST, HIGH);
    delay(10);
    digitalWrite(PIN_LCD_RST, LOW);
    delay(20);
    digitalWrite(PIN_LCD_RST, HIGH);
    delay(150);
    cmd8(0x11);  // SLPOUT
    delay(120);
    cmd8(0x3A);  // COLMOD: 16-bit RGB565
    wr8(0x55);
    cmd8(0x36);  // MADCTL: landscape
    wr8(0x60);
    // no INVON: user saw inverted colors -> non-IPS panel
    cmd8(0x13);  // NORON
    cmd8(0x29);  // DISPON
    delay(20);
}
static void bbFill(uint16_t color) {
    cmd8(0x2A);  // CASET 0..319
    wr8(0x00); wr8(0x00); wr8(0x01); wr8(0x3F);
    cmd8(0x2B);  // RASET 0..239
    wr8(0x00); wr8(0x00); wr8(0x00); wr8(0xEF);
    cmd8(0x2C);  // RAMWR
    uint8_t hi = color >> 8, lo = color & 0xFF;
    for (uint32_t i = 0; i < 320UL * 240UL; i++) {
        wr8(hi);
        wr8(lo);
    }
}

static Arduino_DataBus *camBus = nullptr;
static Arduino_GFX *camGfx = nullptr;
static bool camBeginOk = false;

void setup() { Serial.begin(115200); }

void loop() {
    // Phase 1: LCD_CAM path on untouched pins (fresh after restart)
    Serial.println("BB-DIAG: LCD_CAM init + ORANGE");
    camBus = new Arduino_ESP32LCD8(
        PIN_LCD_RS, PIN_LCD_CS, PIN_LCD_WR, -1,
        PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3,
        PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7);
    camGfx = new Arduino_ST7789(camBus, PIN_LCD_RST, 1,
                                false /* not IPS */, 240, 320);
    camBeginOk = camGfx->begin(8000000);
    camGfx->fillScreen(ORANGE);
    camGfx->setTextSize(4);
    camGfx->setTextColor(BLACK);
    camGfx->setCursor(60, 100);
    camGfx->print("LCD CAM");
    delay(2500);

    // Phase 2: read a pixel back from GRAM over the bit-bang path.
    // If LCD_CAM writes reached the panel, (10,10) holds orange.
    bbPins();
    cmd8(0x2A);  // CASET 10..12
    wr8(0x00); wr8(10); wr8(0x00); wr8(12);
    cmd8(0x2B);  // RASET 10..12
    wr8(0x00); wr8(10); wr8(0x00); wr8(12);
    cmd8(0x2E);  // RAMRD
    busIn();
    rd8();  // dummy
    uint8_t r = rd8(), g = rd8(), b = rd8();
    busOut();
    Serial.printf(
        "BB-DIAG: cam_begin=%d readback RGB=%02X %02X %02X "
        "(orange => ~F8 A0 00)\n",
        camBeginOk, r, g, b);

    // Phase 3: known-good bit-bang RGB cycle
    bbInit();
    bbFill(0xF800);  // red
    delay(1500);
    bbFill(0x07E0);  // green
    delay(1500);
    bbFill(0x001F);  // blue
    delay(1500);

    ESP.restart();  // clean pin state for the next LCD_CAM round
}

#elif defined(DISPLAY_DIAG)
// ---------------------------------------------------------------------------
// Display diagnostic: cycles driver/speed combos, one per boot (soft-restart
// every 6s). Watch the screen and note which color + label appears.
// ---------------------------------------------------------------------------
#include <Arduino_GFX_Library.h>

#include "config/pins.h"

RTC_NOINIT_ATTR static uint32_t diagBootCount;

void setup() {
    Serial.begin(115200);
    if (esp_reset_reason() == ESP_RST_POWERON) diagBootCount = 0;
    uint32_t mode = diagBootCount % 4;
    diagBootCount++;

    Arduino_DataBus *bus = new Arduino_ESP32LCD8(
        PIN_LCD_RS, PIN_LCD_CS, PIN_LCD_WR, -1,
        PIN_LCD_D0, PIN_LCD_D1, PIN_LCD_D2, PIN_LCD_D3,
        PIN_LCD_D4, PIN_LCD_D5, PIN_LCD_D6, PIN_LCD_D7);

    Arduino_GFX *gfx;
    const char *label;
    uint16_t color;
    int32_t speed = (mode < 2) ? 8000000 : 1000000;
    if (mode % 2 == 0) {
        gfx = new Arduino_ST7789(bus, PIN_LCD_RST, 1, true, 240, 320);
        label = (mode < 2) ? "ST7789 8MHz" : "ST7789 1MHz";
        color = (mode < 2) ? RED : BLUE;
    } else {
        gfx = new Arduino_ILI9341(bus, PIN_LCD_RST, 1, false);
        label = (mode < 2) ? "ILI9341 8MHz" : "ILI9341 1MHz";
        color = (mode < 2) ? GREEN : YELLOW;
    }

    bool ok = gfx->begin(speed);
    Serial.printf("DIAG mode=%lu driver=%s begin=%d\n",
                  (unsigned long)mode, label, ok);
    gfx->fillScreen(color);
    gfx->setTextSize(3);
    gfx->setTextColor(WHITE);
    gfx->setCursor(30, 100);
    gfx->print(label);

    uint32_t until = millis() + 6000;
    while (millis() < until) taskYIELD();
    ESP.restart();
}

void loop() {}

#else  // normal firmware

#include <esp_task_wdt.h>

#include "config/pins.h"
#include "emu/emulator.h"
#include "hal/audio.h"
#include "hal/display.h"
#include "hal/input.h"
#include "hal/led.h"
#include "hal/sdcard.h"
#include "net/wifi_upload.h"
#include "sys/reboot.h"
#include "ui/intro.h"
#include "ui/menu.h"
#include "ui/settings.h"

enum class AppState { MENU, SETTINGS, GAME };
static AppState state = AppState::MENU;

void setup() {
    Serial.begin(115200);

    // Liveness watchdog: the GB/NES game tasks subscribe themselves and feed
    // this once per completed frame (see gb_core.cpp / nes_input.cpp). If a
    // stall ever blocks a whole frame from finishing -- the display blitter
    // wedged, or an SD write to the battery save that never returns -- this
    // panics (reboots) instead of the game silently freezing forever with no
    // recovery but a manual power cycle.
    esp_task_wdt_init(8, true);

    bool skipIntro = reboot::consumeSkipIntro();

    if (!display::init()) {
        // Without a display there is nothing to show — log and halt
        Serial.println("FATAL: display init failed");
        for (;;) taskYIELD();
    }

    bool sdOk = sdcard::init();
    bool audioOk = audio::init();
    input::init();
    led::init();
    settings::load();  // apply saved volume / aspect / LED prefs

    Serial.printf("Boot: sd=%d audio=%d psram=%d skipIntro=%d\n", sdOk, audioOk,
                  psramFound(), skipIntro);

    if (!skipIntro)
        intro::play(sdOk, audioOk, psramFound());
    else
        intro::signature();  // branded transition when returning from a game
    menu::enter();
}

// Gentle ambient LED while browsing (cyan breathe), off if disabled.
static void ambientLed() {
    if (settings::ledEnabled()) {
        led::breathe(0, 180, 255, millis());
    }
}

void loop() {
    switch (state) {
        case AppState::MENU: {
            ambientLed();
            wifiupload::handle();  // serve web uploads while browsing
            String romPath;
            menu::Action a = menu::update(romPath);
            if (a == menu::ACT_LAUNCH) {
                if (emu::loadRom(romPath)) {
                    wifiupload::stop();  // free CPU/RAM for the emulator
                    if (settings::ledEnabled()) led::set(0, 255, 40);  // green
                    state = AppState::GAME;
                } else {
                    display::statusLine("Failed to load ROM!", RED);
                }
            } else if (a == menu::ACT_SETTINGS) {
                settings::enter();
                state = AppState::SETTINGS;
            }
            break;
        }

        case AppState::SETTINGS: {
            if (settings::ledEnabled())
                led::breathe(180, 0, 255, millis());  // magenta breathe
            if (settings::update()) {
                menu::enter();
                state = AppState::MENU;
            }
            break;
        }

        case AppState::GAME:
            // GB returns here directly (clean, no reboot); NES exits via a
            // reboot (its branded return is on the skip-intro boot path).
            emu::run();
            intro::signature();
            emu::teardown();
            menu::enter();
            state = AppState::MENU;
            break;
    }
}


#endif  // DISPLAY_DIAG
