#include "input.h"

#include <Preferences.h>

#include "../config/pins.h"

namespace input {

// --- Button Mapping ---
static PhysicalButton g_mapping[LOG_COUNT];
static const char *kMapNvsNamespace = "keymap";

// Some of this shield's tactile switches (esp. over long jumper wires on a
// breadboard) chatter for longer than a clean 20ms settle window, which was
// occasionally letting a single tap slip through as two logical press-edges
// ("ghost double-click", most visible on BACK/F). 30ms is still snappy for a
// human press but covers that chatter.
static const uint32_t kDebounceMs = 30;

// Debounce state for PHYSICAL buttons (digital buttons A-F-K + analog-axis
// pseudo-buttons UP/DOWN/LEFT/RIGHT all go through the same debounce path).
static bool physical_stableState[PHY_COUNT];
static bool physical_lastRaw[PHY_COUNT];
static uint32_t physical_lastChangeMs[PHY_COUNT];
static bool physical_pressEdge[PHY_COUNT];

// Final state for LOGICAL buttons
static bool logical_stableState[LOG_COUNT];
static bool logical_pressEdge[LOG_COUNT];

// Factory defaults. LOG_SELECT is deliberately left unmapped here (the
// shield only has 7 real inputs: A-F + K, all already spoken for) --
// setMapping() from the button-mapping settings screen is how someone
// gives it a home, e.g. doubling it up on an existing button the same way
// E already covers both Menu and Start.
static void applyDefaultMapping() {
    for (uint8_t i = 0; i < LOG_COUNT; i++) g_mapping[i] = PHY_NONE;

    g_mapping[LOG_UP]     = PHY_A;     // زرار A بيطلع فوق
    g_mapping[LOG_DOWN]   = PHY_C;     // زرار C بينزل تحت
    g_mapping[LOG_LEFT]   = PHY_D;     // زرار D بيروح شمال
    g_mapping[LOG_RIGHT]  = PHY_B;     // زرار B بيروح يمين

    g_mapping[LOG_A]      = PHY_K;     // كبسة الجويستيك -> Confirm / GB A
    g_mapping[LOG_MENU]   = PHY_E;     // زرار E -> Game Pause / Menu (في القوائم)
    g_mapping[LOG_START]  = PHY_E;     // نفس زرار E -> Start (جوه اللعبة نفسها)
    g_mapping[LOG_BACK]   = PHY_F;     // زرار F -> Hard Back (في القوائم)
    g_mapping[LOG_B]      = PHY_F;     // نفس زرار F -> Action B (جوه اللعبة نفسها)
}

static void saveMappingToNvs() {
    Preferences p;
    p.begin(kMapNvsNamespace, false);
    char key[4];
    for (uint8_t i = 0; i < LOG_COUNT; i++) {
        snprintf(key, sizeof(key), "m%u", (unsigned)i);
        p.putUChar(key, (uint8_t)g_mapping[i]);
    }
    p.end();
}

// Overlays any persisted overrides on top of whatever's already in
// g_mapping (the factory defaults). A logical button with no stored key
// (fresh device, or one added after this shipped) just keeps its default.
static void loadMappingFromNvs() {
    Preferences p;
    p.begin(kMapNvsNamespace, true);
    char key[4];
    for (uint8_t i = 0; i < LOG_COUNT; i++) {
        snprintf(key, sizeof(key), "m%u", (unsigned)i);
        uint8_t v = p.getUChar(key, PHY_COUNT);  // PHY_COUNT = "not stored"
        if (v < PHY_COUNT) g_mapping[i] = (PhysicalButton)v;
    }
    p.end();
}

void init() {
#ifdef INPUT_ANALOG_JOYSTICK
    pinMode(PIN_JOY_VRX, INPUT);
    pinMode(PIN_JOY_VRY, INPUT);
#endif

    // تفعيل المقاومة الداخلية الرافعة لكل الأزرار
    pinMode(PIN_BTN_A, INPUT_PULLUP);
    pinMode(PIN_BTN_B, INPUT_PULLUP);
    pinMode(PIN_BTN_C, INPUT_PULLUP);
    pinMode(PIN_BTN_D, INPUT_PULLUP);
    pinMode(PIN_BTN_E, INPUT_PULLUP);
    pinMode(PIN_BTN_F, INPUT_PULLUP);
    pinMode(PIN_BTN_K, INPUT_PULLUP);

    applyDefaultMapping();
    loadMappingFromNvs();  // overlay any saved customisation

    for (uint8_t i = 0; i < PHY_COUNT; i++) {
        physical_stableState[i] = false;
        physical_lastRaw[i] = false;
        physical_lastChangeMs[i] = 0;
        physical_pressEdge[i] = false;
    }
    for (uint8_t i = 0; i < LOG_COUNT; i++) {
        logical_stableState[i] = false;
        logical_pressEdge[i] = false;
    }
}

// Guard window (ms) during which the analog axes are ignored entirely.
// Extended by two independent triggers: (1) any joystick-click activity --
// the click mechanically nudges the pot wiper and spikes the axes for a
// beat -- and (2) input::flush(), called on every screen transition, since
// a fresh screen's first poll() was seeing the same kind of spurious
// direction (reported: entering the game list sometimes auto-opened the
// search overlay). Shared window so whichever trigger fired last wins.
static uint32_t joyGuardUntil = 0;
static const uint32_t kJoyClickGuardMs = 120;
static const uint32_t kJoyFlushGuardMs = 220;

// A handful of ESP32 ADC samples averaged together to knock down single-
// sample noise spikes (the S3's ADC is notably noisy, more so with WiFi
// active) before they ever reach the direction thresholds below.
static int readAnalogAvg(uint8_t pin) {
    long sum = 0;
    const int kSamples = 4;
    for (int i = 0; i < kSamples; i++) sum += analogRead(pin);
    return (int)(sum / kSamples);
}

void poll() {
    uint32_t now = millis();
    bool rawPhysical[PHY_COUNT] = {false};

    // Read the click first: pressing it down mechanically nudges the stick's
    // potentiometer wiper for a beat, which spikes joyX/joyY on its own (seen
    // on hardware: a centre click sometimes read as a RIGHT tap and popped
    // the search screen). Blank the analog axes for a short guard window
    // around any K activity so that spike can't be mistaken for a direction.
    bool rawK = (digitalRead(PIN_BTN_K) == LOW);
    if (rawK) joyGuardUntil = now + kJoyClickGuardMs;
    bool joyGuarded = (now < joyGuardUntil);

#ifdef INPUT_ANALOG_JOYSTICK
    // 1. قراءة محاور الجويستيك الانالوج (متوسط عدة عينات لتقليل الضوضاء)
    int joyX = readAnalogAvg(PIN_JOY_VRX);
    int joyY = readAnalogAvg(PIN_JOY_VRY);
    // Hysteresis: different thresholds to enter vs. stay in a direction, so
    // ADC noise dithering back and forth across one fixed line can't keep
    // re-firing the same press edge (reported: the keyboard felt like it
    // "opened twice in a row very fast"). Widened deadzone (further from
    // centre than a first pass) on top of that, since noise was still
    // occasionally crossing the old, tighter thresholds.
    const int kJoyLow = 700, kJoyLowRelease = 1100;
    const int kJoyHigh = 3300, kJoyHighRelease = 2900;

    // تم عكس شرط فوق وتحت عشان يطابق الشيلد بتاعك
    rawPhysical[PHY_UP] = !joyGuarded &&
        (joyY > (physical_stableState[PHY_UP] ? kJoyHighRelease : kJoyHigh));
    rawPhysical[PHY_DOWN] = !joyGuarded &&
        (joyY < (physical_stableState[PHY_DOWN] ? kJoyLowRelease : kJoyLow));
    rawPhysical[PHY_LEFT] = !joyGuarded &&
        (joyX < (physical_stableState[PHY_LEFT] ? kJoyLowRelease : kJoyLow));
    rawPhysical[PHY_RIGHT] = !joyGuarded &&
        (joyX > (physical_stableState[PHY_RIGHT] ? kJoyHighRelease : kJoyHigh));
#endif

    // 2. قراءة الأزرار الفعلية مباشرة (بما فيها كبسة الجويستيك K)
    rawPhysical[PHY_A] = (digitalRead(PIN_BTN_A) == LOW);
    rawPhysical[PHY_B] = (digitalRead(PIN_BTN_B) == LOW);
    rawPhysical[PHY_C] = (digitalRead(PIN_BTN_C) == LOW);
    rawPhysical[PHY_D] = (digitalRead(PIN_BTN_D) == LOW);
    rawPhysical[PHY_E] = (digitalRead(PIN_BTN_E) == LOW);
    rawPhysical[PHY_F] = (digitalRead(PIN_BTN_F) == LOW);
    rawPhysical[PHY_K] = rawK;

    // 3. Debounce موحّد لكل الأزرار والاتجاهات (بما فيها K)
    for (uint8_t i = 0; i < PHY_COUNT; i++) {
        bool raw = rawPhysical[i];

        if (raw != physical_lastRaw[i]) {
            physical_lastRaw[i] = raw;
            physical_lastChangeMs[i] = now;
        }
        if (raw != physical_stableState[i] && (now - physical_lastChangeMs[i]) >= kDebounceMs) {
            physical_stableState[i] = raw;
            if (raw) physical_pressEdge[i] = true;
        }
    }

    // 4. دمج الاتجاهات وتحديث الحالة المنطقية. كل زرار فيزيائي بيغذي زرار
    // منطقي واحد بس (زي g_mapping) — ما فيش OR إضافي هنا غير لدمج الجويستيك
    // الأنالوج مع أزرار الاتجاه الرقمية.
    for (uint8_t i = 0; i < LOG_COUNT; i++) {
        LogicalButton log_btn = (LogicalButton)i;
        PhysicalButton phy_btn = g_mapping[log_btn];

        bool current_logical_state = false;
        if (phy_btn != PHY_NONE && phy_btn < PHY_COUNT) {
            current_logical_state = physical_stableState[phy_btn];
        }

        switch (log_btn) {
            case LOG_UP:    current_logical_state |= physical_stableState[PHY_UP]; break;
            case LOG_DOWN:  current_logical_state |= physical_stableState[PHY_DOWN]; break;
            case LOG_LEFT:  current_logical_state |= physical_stableState[PHY_LEFT]; break;
            case LOG_RIGHT: current_logical_state |= physical_stableState[PHY_RIGHT]; break;
            default: break;
        }

        if (current_logical_state && !logical_stableState[i]) {
            logical_pressEdge[i] = true;
        }
        logical_stableState[i] = current_logical_state;
    }
}

void flush() {
    for (uint8_t i = 0; i < LOG_COUNT; i++) logical_pressEdge[i] = false;
    // Also drop raw physical edges (used directly by the button-mapping
    // screen): otherwise the very press that navigated into a new screen
    // -- e.g. K, consumed here only at the logical layer -- could still be
    // sitting queued at the physical layer and fire again immediately as
    // an unwanted raw press on that screen's first frame.
    for (uint8_t i = 0; i < PHY_COUNT; i++) physical_pressEdge[i] = false;
    // A fresh screen's first poll() shouldn't trust the analog axes yet --
    // extend the same guard window used for the joystick click (see poll()).
    joyGuardUntil = millis() + kJoyFlushGuardMs;
}

bool held(LogicalButton b) { 
    return (b < LOG_COUNT) ? logical_stableState[b] : false; 
}

bool pressed(LogicalButton b) {
    if (b >= LOG_COUNT) return false;
    bool e = logical_pressEdge[b];
    logical_pressEdge[b] = false;
    return e;
}

bool rawHeld(PhysicalButton p) {
    return (p < PHY_COUNT) ? physical_stableState[p] : false;
}

bool rawPressed(PhysicalButton p) {
    if (p >= PHY_COUNT) return false;
    bool e = physical_pressEdge[p];
    physical_pressEdge[p] = false;
    return e;
}

PhysicalButton anyRawPressed() {
    for (uint8_t p = PHY_UP; p <= PHY_K; p++) {
        if (rawPressed((PhysicalButton)p)) return (PhysicalButton)p;
    }
    return PHY_NONE;
}

PhysicalButton getMapping(LogicalButton b) {
    return (b < LOG_COUNT) ? g_mapping[b] : PHY_NONE;
}

void setMapping(LogicalButton b, PhysicalButton p) {
    if (b >= LOG_COUNT || p >= PHY_COUNT) return;
    g_mapping[b] = p;
    saveMappingToNvs();
}

void resetMapping() {
    applyDefaultMapping();
    saveMappingToNvs();
}

const char* getPhysicalButtonName(PhysicalButton btn) {
    switch(btn) {
        case PHY_UP:    return "Joy Up";
        case PHY_DOWN:  return "Joy Down";
        case PHY_LEFT:  return "Joy Left";
        case PHY_RIGHT: return "Joy Right";
        case PHY_A:     return "Button A (Up)";
        case PHY_B:     return "Button B (Right)";
        case PHY_C:     return "Button C (Down)";
        case PHY_D:     return "Button D (Left)";
        case PHY_E:     return "Button E (Menu/Start)";
        case PHY_F:     return "Button F (Back/B)";
        case PHY_K:     return "Joystick Click (Confirm/A)";
        case PHY_NONE:  return "None";
        default:        return "Unknown";
    }
}

const char* getLogicalButtonName(LogicalButton btn) {
    switch(btn) {
        case LOG_UP:     return "Up";
        case LOG_DOWN:   return "Down";
        case LOG_LEFT:   return "Left";
        case LOG_RIGHT:  return "Right";
        case LOG_A:      return "Action A";
        case LOG_B:      return "Action B";
        case LOG_START:  return "Start";
        case LOG_SELECT: return "Select";
        case LOG_BACK:   return "Back";
        case LOG_MENU:   return "Menu";
        default:         return "Unknown";
    }
}

}  // namespace input