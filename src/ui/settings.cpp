#include "settings.h"

#include <Preferences.h>

#include "../config/pins.h"
#include "../hal/audio.h"
#include "../hal/display.h"
#include "../hal/input.h"
#include "../hal/led.h"
#include "../net/wifi_upload.h"
#include "../sys/reboot.h"
#include "../ui/intro.h"

// Video aspect toggle lives in the emulator video glue.
extern "C" void nes_video_set_fullscreen(int on);

namespace settings {

static const uint16_t COL_CYAN = 0x07FF;
static const uint16_t COL_MAGENTA = 0xF81F;
static const uint16_t COL_YELLOW = 0xFFE0;
static const uint16_t COL_GREEN = 0x07E0;
static const uint16_t COL_WHITE = 0xFFFF;
static const uint16_t COL_GREY = 0x8410;
static const uint16_t COL_DGREY = 0x39E7;
static const uint16_t COL_SELBG = 0x0209;
static const uint16_t COL_BAR = 0x10A2;

enum Item {
    IT_WIFI,
    IT_VIDEO,
    IT_LED,
    IT_VOLUME,
    IT_BRIGHT,
    IT_BUTTONS,
    IT_ABOUT,
    IT_RESTART,
    IT_BACK,
    IT_COUNT
};

// Backlight range: keep a floor so the screen never goes fully dark.
static const uint8_t kBriMin = 32;
static const uint8_t kBriStep = 32;

static int sel = 0;
static bool ledOn = true;
static bool fullscreenPref = true;
static bool showingAbout = false;

// Button-mapping sub-screen. Its own navigation is deliberately raw-input
// only (bypasses the logical layer / user's in-progress custom mapping) so
// a bad remap can never lock someone out of this exact screen.
static bool showingKeymap = false;
static int keymapSel = 0;      // 0..LOG_COUNT-1 = a logical button, LOG_COUNT = "Reset to Defaults"
static int keymapScrollTop = 0;
static bool keymapCapturing = false;
static const int kKeymapRows = input::LOG_COUNT + 1;
// Deliberately conservative (not "however many happen to fit") -- a
// scrolling viewport instead of trusting exact pixel math end-to-end.
static const int kKeymapVisibleRows = 7;

static Arduino_GFX *g() { return display::gfx; }

bool ledEnabled() { return ledOn; }

static void saveNvs() {
    Preferences p;
    p.begin("retro", false);
    p.putUChar("vol", audio::getVolume());
    p.putBool("full", fullscreenPref);
    p.putBool("led", ledOn);
    p.putUChar("bri", display::getBrightness());
    p.end();
}

void load() {
    Preferences p;
    p.begin("retro", true);
    uint8_t vol = p.getUChar("vol", 80);
    fullscreenPref = p.getBool("full", true);
    ledOn = p.getBool("led", true);
    uint8_t bri = p.getUChar("bri", 255);
    p.end();
    audio::setVolume(vol);
    display::setBrightness(bri);
    nes_video_set_fullscreen(fullscreenPref ? 1 : 0);
}

static void centerText(const char *s, int y, uint8_t size, uint16_t color) {
    int x = (SCREEN_WIDTH - (int)strlen(s) * 6 * size) / 2;
    g()->setTextSize(size);
    g()->setTextColor(color);
    g()->setCursor(x, y);
    g()->print(s);
}

static void drawHeader() {
    auto *gfx = g();
    gfx->fillRect(0, 0, SCREEN_WIDTH, 34, COL_BAR);
    gfx->fillRect(0, 34, SCREEN_WIDTH, 2, COL_MAGENTA);
    gfx->setTextSize(2);
    gfx->setTextColor(COL_CYAN);
    gfx->setCursor(10, 9);
    gfx->print("SETTINGS");
}

// Shared by the main list (9 rows) and the button-mapping screen (11 rows:
// 10 logical buttons + "Reset to Defaults") -- sized for the taller of the
// two so nothing overflows into the footer bar.
static int itemY(int idx) { return 43 + idx * 16; }

static void row(int idx, int y, const char *label, const String &value,
                uint16_t valColor) {
    auto *gfx = g();
    bool s = (idx == sel);
    gfx->fillRect(6, y - 1, SCREEN_WIDTH - 12, 17, BLACK);  // self-clear
    if (s) {
        gfx->fillRect(8, y, SCREEN_WIDTH - 16, 15, COL_SELBG);
        gfx->drawRect(8, y, SCREEN_WIDTH - 16, 15, COL_CYAN);
    }
    gfx->setTextSize(1);
    gfx->setTextColor(s ? COL_WHITE : COL_GREY);
    gfx->setCursor(18, y + 6);
    gfx->print(label);
    gfx->setTextColor(valColor);
    gfx->setCursor(SCREEN_WIDTH - 20 - (int)value.length() * 6, y + 6);
    gfx->print(value);
}

// Render one settings item by index (label + value + highlight).
static void renderItem(int idx) {
    int y = itemY(idx);
    switch (idx) {
        case IT_WIFI:
            row(idx, y, "WiFi Upload",
                wifiupload::isRunning() ? String("ON") : String("OFF"),
                wifiupload::isRunning() ? COL_GREEN : COL_GREY);
            break;
        case IT_VIDEO:
            row(idx, y, "Screen",
                fullscreenPref ? String("FULLSCREEN") : String("FIT 1:1"),
                COL_CYAN);
            break;
        case IT_LED:
            row(idx, y, "LED Effects", ledOn ? String("ON") : String("OFF"),
                ledOn ? COL_GREEN : COL_GREY);
            break;
        case IT_VOLUME: {
            int v = audio::getVolume();
            String bar = "[";
            for (int i = 0; i < 10; i++) bar += (i < v / 10) ? "#" : "-";
            bar += "]";
            row(idx, y, "Volume", bar, COL_CYAN);
            break;
        }
        case IT_BRIGHT: {
            int pct = (display::getBrightness() * 100) / 255;
            String bar = "[";
            for (int i = 0; i < 10; i++) bar += (i < pct / 10) ? "#" : "-";
            bar += "]";
            row(idx, y, "Brightness", bar, COL_CYAN);
            break;
        }
        case IT_BUTTONS:
            row(idx, y, "Button Mapping", String(""), COL_GREY);
            break;
        case IT_ABOUT:
            row(idx, y, "About", String(""), COL_GREY);
            break;
        case IT_RESTART:
            row(idx, y, "Restart Device", String(""), COL_YELLOW);
            break;
        case IT_BACK:
            row(idx, y, "Back to Games", String(""), COL_GREY);
            break;
    }
}

// row is the on-screen slot (0..kKeymapVisibleRows-1), keymapIdx is which
// logical button (or input::LOG_COUNT for "Reset to Defaults") it shows.
static void keymapRow(int row, int keymapIdx) {
    auto *gfx = g();
    int y = itemY(row);
    bool s = (keymapIdx == keymapSel);
    gfx->fillRect(6, y - 1, SCREEN_WIDTH - 12, 17, BLACK);
    if (s) {
        gfx->fillRect(8, y, SCREEN_WIDTH - 16, 15, COL_SELBG);
        gfx->drawRect(8, y, SCREEN_WIDTH - 16, 15, COL_CYAN);
    }
    gfx->setTextSize(1);
    if (keymapIdx == input::LOG_COUNT) {
        gfx->setTextColor(s ? COL_WHITE : COL_YELLOW);
        gfx->setCursor(18, y + 6);
        gfx->print("Reset to Defaults");
        return;
    }
    gfx->setTextColor(s ? COL_WHITE : COL_GREY);
    gfx->setCursor(18, y + 6);
    gfx->print(input::getLogicalButtonName((input::LogicalButton)keymapIdx));
    String val = input::getPhysicalButtonName(
        input::getMapping((input::LogicalButton)keymapIdx));
    gfx->setTextColor(COL_CYAN);
    gfx->setCursor(SCREEN_WIDTH - 20 - (int)val.length() * 6, y + 6);
    gfx->print(val);
}

static void renderKeymap() {
    auto *gfx = g();
    gfx->fillScreen(BLACK);
    gfx->fillRect(0, 0, SCREEN_WIDTH, 34, COL_BAR);
    gfx->fillRect(0, 34, SCREEN_WIDTH, 2, COL_MAGENTA);
    gfx->setTextSize(2);
    gfx->setTextColor(COL_CYAN);
    gfx->setCursor(10, 9);
    gfx->print("BUTTON MAPPING");

    int lastVisible = keymapScrollTop + kKeymapVisibleRows;
    if (lastVisible > kKeymapRows) lastVisible = kKeymapRows;
    for (int i = keymapScrollTop; i < lastVisible; i++)
        keymapRow(i - keymapScrollTop, i);

    // Simple up/down arrows -- enough to show there's more off-screen
    // without a full scrollbar for an 11-row list.
    if (keymapScrollTop > 0) {
        gfx->setTextColor(COL_CYAN);
        gfx->setCursor(SCREEN_WIDTH - 14, 40);
        gfx->print("^");
    }
    if (lastVisible < kKeymapRows) {
        gfx->setTextColor(COL_CYAN);
        gfx->setCursor(SCREEN_WIDTH - 14, itemY(kKeymapVisibleRows - 1) - 4);
        gfx->print("v");
    }

    gfx->fillRect(0, SCREEN_HEIGHT - 16, SCREEN_WIDTH, 16, COL_BAR);
    gfx->setTextSize(1);
    gfx->setTextColor(COL_GREY);
    gfx->setCursor(8, SCREEN_HEIGHT - 12);
    if (keymapCapturing) {
        gfx->setTextColor(COL_YELLOW);
        gfx->print("Press a button OR tilt stick to assign");
    } else {
        gfx->print("Stick UP/DN move  K assign  F back");
    }
}

static void renderAbout() {
    auto *gfx = g();
    gfx->fillScreen(BLACK);
    centerText("RETRO CONSOLE", 24, 2, COL_CYAN);
    centerText("ESP32-S3 * NES/GB/SMS/GG", 50, 1, COL_GREY);
    centerText("created by", 78, 1, COL_GREY);
    centerText(intro::kAuthorName, 92, 3, COL_MAGENTA);
    centerText("nofrendo (LGPL)", 142, 1, COL_DGREY);
    centerText("Peanut-GB (MIT)", 154, 1, COL_DGREY);
    centerText("SMS Plus (non-commercial + GPLv2)", 166, 1, COL_DGREY);
    centerText("SET: back", SCREEN_HEIGHT - 16, 1, COL_YELLOW);
}

static void draw() {
    if (showingKeymap) {
        renderKeymap();
        return;
    }
    if (showingAbout) {
        renderAbout();
        return;
    }
    auto *gfx = g();
    gfx->fillScreen(BLACK);
    drawHeader();

    for (int i = 0; i < IT_COUNT; i++) renderItem(i);

    gfx->setTextSize(1);
    if (wifiupload::isRunning()) {
        gfx->setTextColor(COL_YELLOW);
        gfx->setCursor(14, 210);
        gfx->printf("WiFi %s / %s  ->  http://%s", wifiupload::kSsid,
                    wifiupload::kPass, wifiupload::ipAddress().c_str());
    } else {
        gfx->setTextColor(COL_DGREY);
        gfx->setCursor(14, 212);
        gfx->print("UP/DOWN  MID select  L/R adjust  SET back");
    }
}

void enter() {
    sel = 0;
    showingAbout = false;
    showingKeymap = false;
    keymapCapturing = false;
    input::flush();  // drop whatever edge (e.g. MENU) opened this screen
    draw();
}

bool update() {
    input::poll();
    wifiupload::handle();

    if (showingAbout) {
        if (input::pressed(input::LOG_BACK) || input::pressed(input::LOG_A)) {
            showingAbout = false;
            draw();
        }
        return false;
    }

    // Button-mapping screen: deliberately reads RAW physical input (the
    // stick for up/down, K to select, F to leave), never the logical layer
    // -- so however the user has (mid-edit) scrambled their own mapping,
    // this screen stays navigable and they can always reach "Reset to
    // Defaults" or just back out.
    if (showingKeymap) {
        if (keymapCapturing) {
            input::PhysicalButton p = input::anyRawPressed();
            if (p != input::PHY_NONE) {
                input::setMapping((input::LogicalButton)keymapSel, p);
                audio::beep(1568, 30);
                keymapCapturing = false;
                draw();
            }
            return false;
        }
        if (input::rawPressed(input::PHY_UP) && keymapSel > 0) {
            keymapSel--;
            if (keymapSel < keymapScrollTop) keymapScrollTop = keymapSel;
            draw();
        } else if (input::rawPressed(input::PHY_DOWN) && keymapSel < kKeymapRows - 1) {
            keymapSel++;
            if (keymapSel >= keymapScrollTop + kKeymapVisibleRows)
                keymapScrollTop = keymapSel - kKeymapVisibleRows + 1;
            draw();
        } else if (input::rawPressed(input::PHY_K)) {
            if (keymapSel == input::LOG_COUNT) {
                input::resetMapping();
                audio::beep(660, 20);
                audio::beep(990, 20);
            } else {
                keymapCapturing = true;
            }
            draw();
        } else if (input::rawPressed(input::PHY_F)) {
            showingKeymap = false;
            // F is also the physical source of LOG_BACK (see g_mapping):
            // the same press that just exited this screen at the raw layer
            // left LOG_BACK's logical edge queued too. Without this, the
            // outer list's own LOG_BACK check below would immediately fire
            // on the very next frame and exit Settings as well -- one F
            // press reads as two "back" actions in a row.
            input::flush();
            draw();
        }
        return false;
    }

    // Navigation only repaints the two affected rows -> no flicker.
    int oldSel = sel;
    if (input::pressed(input::LOG_UP) && sel > 0) {
        sel--;
        renderItem(oldSel);
        renderItem(sel);
    }
    if (input::pressed(input::LOG_DOWN) && sel < IT_COUNT - 1) {
        sel++;
        renderItem(oldSel);
        renderItem(sel);
    }

    bool dirty = false;
    if (sel == IT_VOLUME) {
        int v = audio::getVolume();
        if (input::pressed(input::LOG_LEFT) && v >= 10) {
            audio::setVolume(v - 10);
            saveNvs();
            audio::beep(660, 15);
            renderItem(IT_VOLUME);
        }
        if (input::pressed(input::LOG_RIGHT) && v <= 90) {
            audio::setVolume(v + 10);
            saveNvs();
            audio::beep(990, 15);
            renderItem(IT_VOLUME);
        }
    }
    if (sel == IT_BRIGHT) {
        int b = display::getBrightness();
        if (input::pressed(input::LOG_LEFT) && b > kBriMin) {
            int nb = b - kBriStep;
            if (nb < kBriMin) nb = kBriMin;
            display::setBrightness((uint8_t)nb);
            saveNvs();
            renderItem(IT_BRIGHT);
        }
        if (input::pressed(input::LOG_RIGHT) && b < 255) {
            int nb = b + kBriStep;
            if (nb > 255) nb = 255;
            display::setBrightness((uint8_t)nb);
            saveNvs();
            renderItem(IT_BRIGHT);
        }
    }

    if (input::pressed(input::LOG_A)) {
        audio::beep(1320, 20);
        switch (sel) {
            case IT_WIFI:
                if (wifiupload::isRunning())
                    wifiupload::stop();
                else
                    wifiupload::start();
                dirty = true;
                break;
            case IT_VIDEO:
                fullscreenPref = !fullscreenPref;
                nes_video_set_fullscreen(fullscreenPref ? 1 : 0);
                saveNvs();
                dirty = true;
                break;
            case IT_LED:
                ledOn = !ledOn;
                if (!ledOn) led::off();
                saveNvs();
                dirty = true;
                break;
            case IT_BUTTONS:
                showingKeymap = true;
                keymapSel = 0;
                keymapScrollTop = 0;
                keymapCapturing = false;
                input::flush();
                draw();
                return false;
            case IT_ABOUT:
                showingAbout = true;
                draw();
                return false;
            case IT_RESTART:
                g()->fillScreen(BLACK);
                centerText("RESTARTING...", 110, 2, COL_YELLOW);
                delay(400);
                reboot::hard();
                break;
            case IT_BACK:
                return true;
        }
    }

    // SET or RST = consistent Back to the game list
    if (input::pressed(input::LOG_BACK))
        return true;

    if (dirty) draw();
    return false;
}

}  // namespace settings
