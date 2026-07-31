#include "menu.h"

#include <SD.h>
#include <ctype.h>
#include <esp_system.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "../config/pins.h"
#include "../hal/audio.h"
#include "../hal/display.h"
#include "../hal/input.h"
#include "../hal/sdcard.h"

// Canvas-rendered, system-categorised game launcher with a global index,
// smooth scrolling and a preview panel. Everything is drawn to a PSRAM
// framebuffer and flushed once per frame -> flicker-free animation.

namespace menu {

static const char *kRoot = "/roms";

// ---- systems (each emulator is its own "folder") ---------------------------
enum Sys { SYS_NES, SYS_GB, SYS_SMS, SYS_GENESIS, SYS_COUNT };
static const char *SYS_NAME[SYS_COUNT] = {"NES", "Game Boy", "Sega SMS/GG", "Sega Genesis"};
static const char *SYS_CORE[SYS_COUNT] = {"nofrendo", "Peanut-GB", "SMS Plus", "Gwenesis"};

// ---- palette ---------------------------------------------------------------
static const uint16_t COL_BG = 0x0000;
static const uint16_t COL_PANEL = 0x0841;
static const uint16_t COL_BAR = 0x0A29;
static const uint16_t COL_ACCENT = 0x07FF;
static const uint16_t COL_PINK = 0xF81F;
static const uint16_t COL_NESC = 0x5D9F;
static const uint16_t COL_GBC = 0x37E6;
static const uint16_t COL_SMSC = 0xFBC0;  // amber-ish, distinct from NES blue / GB green
static const uint16_t COL_GENC = 0xF800;  // red, Genesis/Mega Drive branding
static const uint16_t COL_WHITE = 0xFFFF;
static const uint16_t COL_GREY = 0x9CD3;
static const uint16_t COL_DGREY = 0x39E7;
static const uint16_t COL_YELLOW = 0xFFE0;
static const uint16_t COL_SELBG = 0x0A6B;

static uint16_t sysColor(int s) {
    if (s == SYS_GB) return COL_GBC;
    if (s == SYS_SMS) return COL_SMSC;
    if (s == SYS_GENESIS) return COL_GENC;
    return COL_NESC;
}

// ---- layout ----------------------------------------------------------------
static const int kListX = 6;
static const int kListW = 200;
static const int kListTop = 44;
static const int kRowH = 21;
static const int kRows = 8;
static const int kPrevX = 212;

// ---- global index (PSRAM) --------------------------------------------------
static const int kPathLen = 160;
struct Game {
    char path[kPathLen];  // relative to /roms, e.g. "A/Game.nes"
    uint8_t sys;
};
static int gMaxGames = 6000;  // must exceed the PC-built index size
static Game *gGames = nullptr;
static int gGameCount = 0;
static int gSysCount[SYS_COUNT] = {0};
static int gSysStart[SYS_COUNT + 1] = {0};

// view state
static int gLevel = 0;   // 0 = systems, 1 = games
static int gCurSys = 0;  // active system at level 1
static int *gView = nullptr;
static int gViewCount = 0;
static int selected = 0;
static int targetTop = 0;
static float scrollF = 0.0f;

// box-art cover state
static const int kCoverMax = 128;
static uint16_t *gCoverBuf = nullptr;  // PSRAM, kCoverMax*kCoverMax RGB565
static int gCoverW = 0, gCoverH = 0;
static int gCoverIdx = -1;    // gGames index whose cover is in the buffer
static int gCoverTried = -1;  // last index we attempted (avoids re-reads)

// search
static bool gSearch = false;
static char gQuery[40] = {0};
static int gQueryLen = 0;
static int kbx = 0, kby = 0;
static bool gFiltered = false;
static const char *KB[5] = {"ABCDEFGH", "IJKLMNOP", "QRSTUVWX", "YZ012345",
                            "6789 <>."};

// persistence across the game-exit reboot
static bool gFirstEnter = true;
static bool gForceRefresh = false;
RTC_NOINIT_ATTR static int rtcLevel, rtcSys, rtcSel;
RTC_NOINIT_ATTR static uint32_t rtcMagic;
static const uint32_t MAGIC = 0x4D454E55u;

// ---- canvas ----------------------------------------------------------------
static Arduino_Canvas *gCanvas = nullptr;
static Arduino_GFX *cv = nullptr;  // draw target (canvas, or direct fallback)
static bool useCanvas = false;

static void ensureCanvas() {
    if (cv) return;
    gCanvas = new Arduino_Canvas(SCREEN_WIDTH, SCREEN_HEIGHT, display::gfx);
    if (gCanvas && gCanvas->begin(GFX_SKIP_OUTPUT_BEGIN)) {
        cv = gCanvas;
        useCanvas = true;
    } else {
        cv = display::gfx;  // no PSRAM canvas: draw straight to the panel
        useCanvas = false;
    }
}
static void flush() {
    if (useCanvas) gCanvas->flush();
}

// ---- helpers ---------------------------------------------------------------
static int sysOf(const char *n) {
    int len = strlen(n);
    if (len >= 4 && strcasecmp(n + len - 4, ".nes") == 0) return SYS_NES;
    if (len >= 4 && strcasecmp(n + len - 4, ".gbc") == 0) return SYS_GB;
    if (len >= 3 && strcasecmp(n + len - 3, ".gb") == 0) return SYS_GB;
    if (len >= 4 && strcasecmp(n + len - 4, ".sms") == 0) return SYS_SMS;
    if (len >= 3 && strcasecmp(n + len - 3, ".gg") == 0) return SYS_SMS;
    if (len >= 3 && strcasecmp(n + len - 3, ".md") == 0) return SYS_GENESIS;
    if (len >= 4 && strcasecmp(n + len - 4, ".gen") == 0) return SYS_GENESIS;
    if (len >= 4 && strcasecmp(n + len - 4, ".bin") == 0) return SYS_GENESIS;
    return -1;
}
static const char *baseName(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? s + 1 : path;
}
static String niceName(const char *path) {
    String b = baseName(path);
    int dot = b.lastIndexOf('.');
    if (dot > 0) b = b.substring(0, dot);
    return b;
}
static bool containsCI(const char *hay, const char *needle) {
    if (!*needle) return true;
    for (const char *h = hay; *h; h++) {
        const char *a = h, *b = needle;
        while (*a && *b &&
               tolower((unsigned char)*a) == tolower((unsigned char)*b))
            a++, b++;
        if (!*b) return true;
    }
    return false;
}
static int cmpGames(const void *a, const void *b) {
    const Game *ga = (const Game *)a, *gb = (const Game *)b;
    if (ga->sys != gb->sys) return (int)ga->sys - (int)gb->sys;
    return strcasecmp(baseName(ga->path), baseName(gb->path));
}

static Game &curGame() { return gGames[gView[selected]]; }

// ---- index build + cache ---------------------------------------------------
static void ensureBuffers() {
    if (gGames) return;
    gGames = (Game *)ps_malloc((size_t)gMaxGames * sizeof(Game));
    gView = (int *)ps_malloc((size_t)gMaxGames * sizeof(int));
    if (!gGames) {
        gMaxGames = 300;
        gGames = (Game *)malloc((size_t)gMaxGames * sizeof(Game));
        gView = (int *)malloc((size_t)gMaxGames * sizeof(int));
    }
    if (!gCoverBuf)
        gCoverBuf = (uint16_t *)ps_malloc((size_t)kCoverMax * kCoverMax * 2);
}

// ---- box-art covers (raw RGB565 files: "<game>.rgb") -----------------------
static String coverPath(int gi) {
    String p = String(kRoot) + "/" + gGames[gi].path;
    int dot = p.lastIndexOf('.');
    if (dot > 0) p = p.substring(0, dot);
    return p + ".rgb";
}
static void loadCover(int gi) {
    if (gCoverIdx == gi) return;
    gCoverIdx = -2;  // "no cover" until proven otherwise
    gCoverW = gCoverH = 0;
    if (!gCoverBuf || gi < 0) return;
    File f = SD.open(coverPath(gi), FILE_READ);
    if (!f) return;
    uint16_t wh[2] = {0, 0};
    if (f.read((uint8_t *)wh, 4) != 4) {
        f.close();
        return;
    }
    int w = wh[0], h = wh[1];
    if (w < 1 || h < 1 || w > kCoverMax || h > kCoverMax) {
        f.close();
        return;
    }
    size_t bytes = (size_t)w * h * 2;
    if (f.read((uint8_t *)gCoverBuf, bytes) != bytes) {
        f.close();
        return;
    }
    f.close();
    gCoverW = w;
    gCoverH = h;
    gCoverIdx = gi;
}

static void drawBuildScreen(int n) {
    cv->fillScreen(COL_BG);
    cv->setTextSize(2);
    cv->setTextColor(COL_ACCENT);
    cv->setCursor(40, 96);
    cv->print("Indexing games");
    cv->setTextSize(1);
    cv->setTextColor(COL_YELLOW);
    char b[32];
    snprintf(b, sizeof(b), "%d found (one time)...", n);
    cv->setCursor(40, 126);
    cv->print(b);
    flush();
}

static const char *kIndexFile = "/roms/.gameindex";
static const uint32_t INDEX_VER = 0x47494403u;  // bumped: SYS_GENESIS added to Sys

static bool loadIndex() {
    File f = SD.open(kIndexFile, FILE_READ);
    if (!f) return false;
    uint32_t ver = 0;
    if (f.read((uint8_t *)&ver, 4) != 4 || ver != INDEX_VER) {
        f.close();
        return false;
    }
    int cnt = 0;
    if (f.read((uint8_t *)&cnt, 4) != 4 || cnt < 0 || cnt > gMaxGames) {
        f.close();
        return false;
    }
    size_t bytes = (size_t)cnt * sizeof(Game);
    if (f.read((uint8_t *)gGames, bytes) != bytes) {
        f.close();
        return false;
    }
    f.read((uint8_t *)gSysCount, sizeof(gSysCount));
    f.close();
    gGameCount = cnt;
    return true;
}
static void saveIndex() {
    File f = SD.open(kIndexFile, FILE_WRITE);
    if (!f) return;
    f.write((const uint8_t *)&INDEX_VER, 4);
    f.write((const uint8_t *)&gGameCount, 4);
    f.write((const uint8_t *)gGames, (size_t)gGameCount * sizeof(Game));
    f.write((const uint8_t *)gSysCount, sizeof(gSysCount));
    f.close();
}

static void buildIndex() {
    gGameCount = 0;
    memset(gSysCount, 0, sizeof(gSysCount));
    if (!gGames || !sdcard::isMounted()) return;

    static String queue[512];
    int qh = 0, qt = 0;
    queue[qt++] = String(kRoot);
    uint32_t lastDraw = 0;
    while (qh < qt && gGameCount < gMaxGames) {
        String p = queue[qh++];
        File dir = SD.open(p);
        if (!dir || !dir.isDirectory()) continue;
        File e;
        while ((e = dir.openNextFile()) && gGameCount < gMaxGames) {
            const char *base = baseName(e.name());
            if (base[0] != '.' &&
                strcasecmp(base, "System Volume Information") != 0) {
                if (e.isDirectory()) {
                    if (qt < 512) queue[qt++] = p + "/" + base;
                } else {
                    int s = sysOf(base);
                    if (s >= 0) {
                        String rel = (p.length() > (int)strlen(kRoot))
                                         ? p.substring(strlen(kRoot) + 1) + "/"
                                         : String("");
                        String full = rel + base;
                        strncpy(gGames[gGameCount].path, full.c_str(),
                                kPathLen - 1);
                        gGames[gGameCount].path[kPathLen - 1] = '\0';
                        gGames[gGameCount].sys = (uint8_t)s;
                        gSysCount[s]++;
                        gGameCount++;
                        if (millis() - lastDraw > 200) {
                            drawBuildScreen(gGameCount);
                            lastDraw = millis();
                        }
                    }
                }
            }
            e.close();
        }
        dir.close();
    }
    qsort(gGames, gGameCount, sizeof(Game), cmpGames);
    saveIndex();
}

static void computeSysStart() {
    for (int s = 0; s <= SYS_COUNT; s++) gSysStart[s] = 0;
    for (int i = 0; i < gGameCount; i++) gSysStart[gGames[i].sys + 1]++;
    for (int s = 1; s <= SYS_COUNT; s++) gSysStart[s] += gSysStart[s - 1];
}

// build the level-1 view (games of gCurSys, optionally filtered by query)
static void rebuildView() {
    gViewCount = 0;
    int a = gSysStart[gCurSys], b = gSysStart[gCurSys + 1];
    for (int i = a; i < b; i++) {
        if (!gFiltered || containsCI(baseName(gGames[i].path), gQuery))
            gView[gViewCount++] = i;
    }
}

// ---- rendering -------------------------------------------------------------
static void drawHeader(const char *title, const char *sub) {
    cv->fillRect(0, 0, SCREEN_WIDTH, 34, COL_BAR);
    cv->fillRect(0, 34, SCREEN_WIDTH, 2, COL_PINK);
    cv->setTextSize(1);
    cv->setTextColor(COL_ACCENT);
    cv->setCursor(10, 6);
    cv->print(title);
    cv->setTextColor(COL_GREY);
    cv->setCursor(10, 22);
    cv->print(sub);
}

static void drawScrollbar(int count) {
    int tx = SCREEN_WIDTH - 4, ty = kListTop, th = kRows * kRowH;
    if (count <= kRows) return;
    cv->drawFastVLine(tx, ty, th, COL_DGREY);
    int h = th * kRows / count;
    if (h < 8) h = 8;
    int mt = count - kRows;
    int y = ty + (th - h) * targetTop / (mt > 0 ? mt : 1);
    cv->fillRect(tx - 1, y, 4, h, COL_ACCENT);
}

// preview panel: real box art if a "<game>.rgb" cover exists, else a
// stylised placeholder. Info (name/core/position) sits at the bottom.
static void drawPreview() {
    int x = kPrevX, y = kListTop, w = SCREEN_WIDTH - kPrevX - 6, h = 150;
    if (gViewCount == 0) return;
    Game &gm = curGame();
    int gi = gView[selected];
    uint16_t c = sysColor(gm.sys);

    cv->fillRoundRect(x, y, w, h, 6, COL_PANEL);
    cv->drawRoundRect(x, y, w, h, 6, c);

    bool haveCover = (gCoverIdx == gi && gCoverW > 0);
    if (haveCover) {
        int aw = gCoverW, ah = gCoverH;
        if (ah > h - 44) ah = h - 44;  // keep room for the caption
        int dx = x + (w - aw) / 2, dy = y + 5;
        cv->draw16bitRGBBitmap(dx, dy, gCoverBuf, gCoverW, gCoverH);
        cv->drawRect(dx - 1, dy - 1, aw + 2, ah + 2, COL_DGREY);
    } else {
        cv->fillRoundRect(x + 8, y + 10, w - 16, 36, 4, c);
        cv->setTextSize(2);
        cv->setTextColor(COL_BG);
        int tw = (int)strlen(SYS_NAME[gm.sys]) * 12;
        cv->setCursor(x + (w - tw) / 2, y + 18);
        cv->print(SYS_NAME[gm.sys]);
        cv->fillRect(x + w / 2 - 14, y + 60, 28, 34, c);
        cv->fillRect(x + w / 2 - 8, y + 60, 16, 8, COL_PANEL);
    }

    cv->setTextSize(1);
    cv->setTextColor(COL_WHITE);
    String nm = niceName(gm.path);
    if (nm.length() > 16) nm = nm.substring(0, 15) + "~";
    cv->setCursor(x + (w - (int)nm.length() * 6) / 2, y + h - 38);
    cv->print(nm);
    cv->setTextColor(COL_GREY);
    const char *core = SYS_CORE[gm.sys];
    cv->setCursor(x + (w - (int)strlen(core) * 6) / 2, y + h - 25);
    cv->print(core);
    cv->setTextColor(COL_YELLOW);
    char pos[16];
    snprintf(pos, sizeof(pos), "%d / %d", selected + 1, gViewCount);
    cv->setCursor(x + (w - (int)strlen(pos) * 6) / 2, y + h - 12);
    cv->print(pos);
}

static void renderGames() {
    cv->fillScreen(COL_BG);

    // list with fractional smooth scroll
    int first = (int)scrollF - 1;
    if (first < 0) first = 0;
    for (int i = first; i < gViewCount && i < first + kRows + 2; i++) {
        int y = kListTop + (int)((i - scrollF) * kRowH);
        if (y < kListTop - kRowH || y > kListTop + kRows * kRowH) continue;
        bool sel = (i == selected);
        Game &gm = gGames[gView[i]];
        uint16_t c = sysColor(gm.sys);
        if (sel) {
            cv->fillRoundRect(kListX, y + 1, kListW, kRowH - 2, 3, COL_SELBG);
            cv->drawRoundRect(kListX, y + 1, kListW, kRowH - 2, 3, COL_ACCENT);
        }
        // colour dot per system
        cv->fillCircle(kListX + 10, y + kRowH / 2, 4, c);
        cv->setTextSize(1);
        cv->setTextColor(sel ? COL_WHITE : COL_GREY);
        cv->setCursor(kListX + 22, y + 6);
        String nm = niceName(gm.path);
        if (nm.length() > 26) nm = nm.substring(0, 25) + "~";
        cv->print(nm);
    }
    // mask overscan of the list area edges
    cv->fillRect(0, kListTop + kRows * kRowH, kListW + 12, 6, COL_BG);
    drawScrollbar(gViewCount);
    drawPreview();

    // Header drawn LAST (not first): the row loop above deliberately lets a
    // row peek in from up to one full row-height above kListTop so it can
    // scroll in/out smoothly, which means while scrolling its dot/text/
    // highlight can transiently reach up into the header's pixel range.
    // Painting the header on top afterwards (same "chrome drawn last"
    // pattern as the status bar below) guarantees it always wins instead of
    // showing a scattered row-colour dot bleeding into the title bar.
    char sub[48];
    snprintf(sub, sizeof(sub), "%s  -  %d games%s", SYS_NAME[gCurSys],
             gViewCount, gFiltered ? "  (search)" : "");
    drawHeader("RETRO CONSOLE", sub);

    cv->fillRect(0, SCREEN_HEIGHT - 18, SCREEN_WIDTH, 18, COL_BAR);
    cv->setTextColor(COL_GREY);
    cv->setCursor(10, SCREEN_HEIGHT - 13);
    cv->print(gFiltered ? "A play  RIGHT search  BACK clear"
                        : "A play  RIGHT search  BACK back");
    flush();
}

// Every system always gets a row, even with 0 games -- an empty system
// silently disappearing (the old behaviour) reads as "this doesn't exist /
// is broken" rather than "add ROMs here". Empty ones are just dimmed.
static void renderSystems() {
    cv->fillScreen(COL_BG);
    drawHeader("RETRO CONSOLE", "Choose a system");
    // Rows are sized to fit ALL systems on one screen (no scrolling) --
    // this list stays short (one entry per emulator core), so a fixed
    // layout that always fits is simpler than scroll state. Row height
    // shrinks as SYS_COUNT grows; tuned to clear the header (y=36) and
    // footer bar (y=SCREEN_HEIGHT-18) for up to ~5 systems.
    const int kSysTop = 40;
    const int kSysSpacing = (SCREEN_HEIGHT - 18 - kSysTop) / SYS_COUNT;
    const int kSysRowH = kSysSpacing - 5;
    for (int s = 0; s < SYS_COUNT; s++) {
        int y = kSysTop + s * kSysSpacing;
        bool sel = (selected == s);
        bool empty = (gSysCount[s] == 0);
        uint16_t c = sysColor(s);
        cv->fillRoundRect(20, y, SCREEN_WIDTH - 40, kSysRowH, 8,
                          sel ? COL_SELBG : COL_PANEL);
        cv->drawRoundRect(20, y, SCREEN_WIDTH - 40, kSysRowH, 8,
                          sel ? COL_ACCENT : (empty ? COL_DGREY : c));
        int iconSize = kSysRowH - 18;
        cv->fillRoundRect(32, y + (kSysRowH - iconSize) / 2, iconSize, iconSize, 4,
                          empty ? COL_DGREY : c);
        cv->setTextSize(2);
        cv->setTextColor(sel ? COL_WHITE : (empty ? COL_GREY : c));
        cv->setCursor(76, y + kSysRowH / 2 - 14);
        cv->print(SYS_NAME[s]);
        cv->setTextSize(1);
        cv->setTextColor(empty ? COL_DGREY : COL_GREY);
        char info[48];
        if (empty)
            snprintf(info, sizeof(info), "no games yet  -  %s", SYS_CORE[s]);
        else
            snprintf(info, sizeof(info), "%d games  -  %s", gSysCount[s],
                     SYS_CORE[s]);
        cv->setCursor(78, y + kSysRowH - 16);
        cv->print(info);
    }
    // Each row already says "no games yet" when empty, so the only thing
    // still worth a dedicated message here is a genuinely missing card.
    if (!sdcard::isMounted()) {
        cv->setTextColor(COL_YELLOW);
        cv->setCursor(60, SCREEN_HEIGHT - 36);
        cv->print("No SD card");
    }
    cv->fillRect(0, SCREEN_HEIGHT - 18, SCREEN_WIDTH, 18, COL_BAR);
    cv->setTextColor(COL_GREY);
    cv->setCursor(10, SCREEN_HEIGHT - 13);
    cv->print("A open   (hold BACK at boot to re-index)");
    flush();
}

static int sysShownCount() { return SYS_COUNT; }
static int shownToSys(int shown) { return shown; }

static void render() {
    if (gLevel == 0)
        renderSystems();
    else
        renderGames();
}

// ease scrollF toward targetTop; returns true while still moving
static bool animateScroll() {
    float d = targetTop - scrollF;
    if (d > -0.15f && d < 0.15f) {
        scrollF = targetTop;
        return false;
    }
    scrollF += d * 0.35f;
    return true;
}

static void clampScroll() {
    if (selected < targetTop) targetTop = selected;
    if (selected >= targetTop + kRows) targetTop = selected - kRows + 1;
    if (targetTop < 0) targetTop = 0;
}

// ---- search keyboard -------------------------------------------------------
static int countMatches() {
    if (gQueryLen == 0) return gSysStart[gCurSys + 1] - gSysStart[gCurSys];
    int c = 0;
    for (int i = gSysStart[gCurSys]; i < gSysStart[gCurSys + 1]; i++)
        if (containsCI(baseName(gGames[i].path), gQuery)) c++;
    return c;
}
static void renderKeyboard() {
    cv->fillScreen(COL_BG);
    drawHeader("SEARCH", SYS_NAME[gCurSys]);
    cv->drawRect(8, 42, SCREEN_WIDTH - 16, 22, COL_ACCENT);
    cv->setTextSize(2);
    cv->setTextColor(COL_WHITE);
    cv->setCursor(14, 46);
    cv->print(gQuery);
    cv->print("_");
    char cnt[24];
    snprintf(cnt, sizeof(cnt), "%d matches", countMatches());
    cv->setTextSize(1);
    cv->setTextColor(COL_GBC);
    cv->setCursor(SCREEN_WIDTH - (int)strlen(cnt) * 6 - 12, 68);
    cv->print(cnt);
    int cw = SCREEN_WIDTH / 8, top = 84, ch = 26;
    for (int r = 0; r < 5; r++)
        for (int c = 0; c < 8; c++) {
            char ch2 = KB[r][c];
            int x = c * cw, y = top + r * ch;
            bool sel = (c == kbx && r == kby);
            if (sel) {
                cv->fillRect(x + 2, y + 2, cw - 4, ch - 4, COL_SELBG);
                cv->drawRect(x + 2, y + 2, cw - 4, ch - 4, COL_ACCENT);
            }
            cv->setTextSize(2);
            cv->setTextColor(sel ? COL_WHITE
                                 : ((ch2 == '<' || ch2 == '>') ? COL_YELLOW
                                                               : COL_WHITE));
            cv->setCursor(x + cw / 2 - 6, y + ch / 2 - 8);
            cv->print(ch2 == ' ' ? '_' : ch2);
        }
    cv->fillRect(0, SCREEN_HEIGHT - 16, SCREEN_WIDTH, 16, COL_BAR);
    cv->setTextSize(1);
    cv->setTextColor(COL_GREY);
    cv->setCursor(8, SCREEN_HEIGHT - 12);
    cv->print("MID type  < del  > run  SET run  RST cancel");
    flush();
}
static void applySearch() {
    gFiltered = (gQueryLen > 0);
    rebuildView();
    selected = 0;
    targetTop = 0;
    scrollF = 0;
    gSearch = false;
    render();
}
static void typeKey() {
    char ch = KB[kby][kbx];
    if (ch == '<') {
        if (gQueryLen > 0) gQuery[--gQueryLen] = '\0';
        audio::beep(500, 8);
    } else if (ch == '>') {
        applySearch();
        return;
    } else if (gQueryLen < (int)sizeof(gQuery) - 1) {
        gQuery[gQueryLen++] = ch;
        gQuery[gQueryLen] = '\0';
        audio::beep(1400, 8);
    }
    renderKeyboard();
}

// ---- state -----------------------------------------------------------------
static void saveState() {
    rtcLevel = gLevel;
    rtcSys = gCurSys;
    rtcSel = selected;
    rtcMagic = MAGIC;
}
static void enterSystem(int s) {
    gCurSys = s;
    gLevel = 1;
    gFiltered = false;
    gQueryLen = 0;
    gQuery[0] = 0;
    rebuildView();
    selected = 0;
    targetTop = 0;
    scrollF = 0;
    audio::beep(1568, 25);
    render();
    saveState();
}

// ---- file manager: delete the selected game --------------------------------
static bool gDelPopup = false;

static void renderDelPopup() {
    int bw = 264, bh = 92, bx = (SCREEN_WIDTH - bw) / 2, by = (SCREEN_HEIGHT - bh) / 2;
    cv->fillRoundRect(bx, by, bw, bh, 6, COL_PANEL);
    cv->drawRoundRect(bx, by, bw, bh, 6, COL_PINK);
    cv->setTextSize(1);
    cv->setTextColor(COL_WHITE);
    cv->setCursor(bx + 14, by + 14);
    cv->print("Delete this game from the card?");
    String nm = niceName(curGame().path);
    if (nm.length() > 32) nm = nm.substring(0, 31) + "~";
    cv->setTextColor(COL_YELLOW);
    cv->setCursor(bx + 14, by + 36);
    cv->print(nm);
    cv->setTextColor(0x07E0);
    cv->setCursor(bx + 14, by + 64);
    cv->print("A = Delete");
    cv->setTextColor(0xF800);
    cv->setCursor(bx + 160, by + 64);
    cv->print("RST = Cancel");
    flush();
}

static void deleteGame() {
    if (gViewCount == 0) return;
    int gi = gView[selected];
    String base = String(kRoot) + "/" + gGames[gi].path;
    SD.remove(base);
    int dot = base.lastIndexOf('.');
    String stem = (dot > 0) ? base.substring(0, dot) : base;
    SD.remove(stem + ".rgb");  // cover
    SD.remove(stem + ".srm");  // GB battery save
    SD.remove(stem + ".sav");  // SMS/GG cart SRAM save
    SD.remove(stem + ".st0");  // quicksave state (GB and SMS/GG)
    for (int i = gi; i < gGameCount - 1; i++) gGames[i] = gGames[i + 1];
    gGameCount--;
    computeSysStart();
    saveIndex();  // keep the prebuilt index in sync
    gCoverIdx = gCoverTried = -1;
    rebuildView();
    if (selected >= gViewCount) selected = gViewCount > 0 ? gViewCount - 1 : 0;
    clampScroll();
    scrollF = targetTop;
    audio::beep(300, 70);
}

void enter() {
    ensureBuffers();
    ensureCanvas();

    // Whatever was pressed in the previous screen (a game, settings) is done
    // with -- don't let a queued edge fire as a phantom press() the instant
    // this screen starts polling.
    input::flush();

    // Load the index once per boot session. A clean GB return keeps it in RAM
    // (instant). Build it on the PC with tools/make_index.ps1; we never
    // re-index on an RST hold (that clashes with the SET+RST exit combo).
    if (gGameCount == 0) {
        if (!loadIndex()) buildIndex();
    }
    computeSysStart();

    if (gFirstEnter) {
        gFirstEnter = false;
        if (esp_reset_reason() == ESP_RST_SW && rtcMagic == MAGIC) {
            gLevel = rtcLevel;
            gCurSys = rtcSys;
            if (gLevel == 1) {
                rebuildView();
                selected = rtcSel;
                if (selected >= gViewCount) selected = 0;
            } else {
                selected = rtcSel;
            }
        }
    } else if (gLevel == 1) {
        rebuildView();  // returning from settings
        if (selected >= gViewCount) selected = 0;
    }
    gForceRefresh = false;
    clampScroll();
    scrollF = targetTop;
    render();
    saveState();
}

Action update(String &outPath) {
    input::poll();

    // ---- delete-confirm popup ----
    if (gDelPopup) {
        if (input::pressed(input::LOG_A)) {
            deleteGame();
            gDelPopup = false;
            render();
        } else if (input::pressed(input::LOG_BACK) ||
                   input::pressed(input::LOG_LEFT)) {
            gDelPopup = false;
            render();
        }
        return ACT_NONE;
    }

    // ---- search mode ----
    if (gSearch) {
        int ox = kbx, oy = kby;
        if (input::pressed(input::LOG_UP) && kby > 0) kby--;
        if (input::pressed(input::LOG_DOWN) && kby < 4) kby++;
        if (input::pressed(input::LOG_LEFT) && kbx > 0) kbx--;
        if (input::pressed(input::LOG_RIGHT) && kbx < 7) kbx++;
        if (ox != kbx || oy != kby) renderKeyboard();
        if (input::pressed(input::LOG_A)) typeKey();  // '>' on the keyboard applies the search
        // NOTE: LOG_B used to also apply the search here, but LOG_B and
        // LOG_BACK are both driven by the same physical button (F) -- one
        // tap fired both handlers back to back (apply, then immediately
        // cancel), which read as BACK "double-triggering". Only BACK cancels
        // now; '>' on the on-screen keyboard is the one way to apply.
        if (input::pressed(input::LOG_BACK)) {
            gSearch = false;
            render();
        }
        return ACT_NONE;
    }

    int count = (gLevel == 0) ? sysShownCount() : gViewCount;

    // ---- navigation (hold to repeat) ----
    static uint32_t holdStart = 0, lastRep = 0;
    uint32_t now = millis();
    bool up = input::held(input::LOG_UP), down = input::held(input::LOG_DOWN);
    int move = 0;
    if (input::pressed(input::LOG_UP)) {
        move = -1;
        holdStart = now;
        lastRep = now;
    } else if (input::pressed(input::LOG_DOWN)) {
        move = 1;
        holdStart = now;
        lastRep = now;
    } else if ((up || down) && holdStart && now - holdStart > 350 &&
               now - lastRep > 40) {
        move = up ? -1 : 1;
        lastRep = now;
    }
    if (!up && !down) holdStart = 0;
    if (move && count > 0) {
        selected += move;
        if (selected < 0) selected = 0;
        if (selected >= count) selected = count - 1;
        clampScroll();
        audio::beep(1150, 6);
    }

    // Opening the search overlay is a bigger disruption than moving the
    // cursor one row, so it gets a stricter gate than a raw press-edge:
    // RIGHT has to be genuinely held for a beat, not just glimpsed for one
    // poll. A bare edge was occasionally reached by analog settling noise
    // right after a screen transition (reported: entering the game list
    // sometimes auto-opened search).
    static uint32_t rightHeldSince = 0;
    static bool rightConsumed = false;
    bool rightNow = input::held(input::LOG_RIGHT);
    if (rightNow) {
        if (!rightHeldSince) rightHeldSince = now;
    } else {
        rightHeldSince = 0;
        rightConsumed = false;
    }
    if (gLevel == 1 && rightNow && !rightConsumed && rightHeldSince &&
        now - rightHeldSince >= 150) {
        rightConsumed = true;
        gSearch = true;
        gQueryLen = 0;
        gQuery[0] = 0;
        kbx = kby = 0;
        input::flush();  // drop the queued RIGHT edge + guard the analog axes
        renderKeyboard();
        return ACT_NONE;
    }

    if (input::pressed(input::LOG_BACK) || input::pressed(input::LOG_LEFT)) {
        if (gLevel == 1) {
            if (gFiltered) {
                gFiltered = false;
                gQueryLen = 0;
                gQuery[0] = 0;
                rebuildView();
                selected = 0;
                targetTop = 0;
                scrollF = 0;
                audio::beep(660, 15);
                render();
            } else {
                gLevel = 0;
                selected = gCurSys;  // land back on the system
                targetTop = 0;
                scrollF = 0;
                audio::beep(660, 20);
                render();
                saveState();
            }
        }
    }

    if (input::pressed(input::LOG_MENU)) {
        audio::beep(880, 18);
        return ACT_SETTINGS;
    }

    // MID: quick tap = open system / launch game; long hold on a game (level
    // 1) = delete confirmation (the on-device file manager).
    static uint32_t midDown = 0;
    static bool midConsumed = false;
    if (input::pressed(input::LOG_A)) {
        midDown = millis();
        midConsumed = false;
    }
    if (input::held(input::LOG_A) && midDown && !midConsumed && gLevel == 1 &&
        gViewCount > 0 && millis() - midDown > 800) {
        gDelPopup = true;
        renderDelPopup();
        midConsumed = true;
    }
    if (!input::held(input::LOG_A)) {
        if (midDown && !midConsumed && count > 0) {
            if (gLevel == 0) {
                enterSystem(shownToSys(selected));
            } else {
                audio::beep(1568, 35);
                delay(40);
                audio::beep(2093, 55);
                outPath = String(kRoot) + "/" + curGame().path;
                saveState();
                midDown = 0;
                return ACT_LAUNCH;
            }
        }
        midDown = 0;
    }

    // ---- animation tick (smooth scroll + breathing selection) ----
    static uint32_t lastFrame = 0;
    bool moving = animateScroll();

    // load box art once the cursor settles on a game (once per game)
    if (gLevel == 1 && gViewCount > 0 && !moving && !move) {
        int gi = gView[selected];
        if (gCoverTried != gi) {
            loadCover(gi);
            gCoverTried = gi;
            render();
            return ACT_NONE;
        }
    }

    if (moving || move || (millis() - lastFrame > 90)) {
        lastFrame = millis();
        render();
    }
    return ACT_NONE;
}

}  // namespace menu
