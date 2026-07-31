/* nofrendo OSD layer for the Retro Console.
 * Adapted from arduino-nofrendo's examples/esp32-nofrendo osd.c
 * (start rewrite from https://github.com/espressif/esp32-nesemu.git).
 * Video, audio and input are routed to our HAL through the display_,
 * osd_sound and controller_ functions in the nes_*.cpp glue files.
 */
#include <string.h>

#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <freertos/timers.h>

#include <esp_heap_caps.h>

#include <noftypes.h>
#include <event.h>
#include <gui.h>
#include <log.h>
#include <nes/nes.h>
#include <nes/nes_pal.h>
#include <nes/nesinput.h>
#include <nofconfig.h>
#include <osd.h>

TimerHandle_t timer;

/* ---- memory: prefer PSRAM for big buffers, internal for fast ones ---- */
void *mem_alloc(int size, bool prefer_fast_memory) {
    if (prefer_fast_memory) {
        return heap_caps_malloc(size, MALLOC_CAP_8BIT);
    }
    return heap_caps_malloc_prefer(size, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
}

/* ---- provided by nes_sound.cpp ---- */
extern int osd_init_sound(void);
extern void osd_stopsound(void);
extern void do_audio_frame(void);
extern void osd_getsoundinfo(sndinfo_t *info);

/* ---- provided by nes_video.cpp ---- */
extern void display_init(void);
extern void display_write_frame(const uint8_t *data[]);
extern void display_clear(void);

/* ---- provided by nes_input.cpp ---- */
extern void controller_init(void);
extern uint32_t controller_read_input(void);

/* Video blit runs on core 0 so the emulation core (core 1) never stalls. */
QueueHandle_t vidQueue;
static void displayTask(void *arg) {
    bitmap_t *bmp = NULL;
    while (1) {
        xQueueReceive(vidQueue, &bmp, portMAX_DELAY);
        display_write_frame((const uint8_t **)bmp->line);
    }
}

static char fb[1];  /* dummy */
bitmap_t *myBitmap;

static int init(int width, int height) { return 0; }
static void shutdown(void) {}
static int set_mode(int width, int height) { return 0; }

/* NES palette -> RGB565 lookup used by the fast indexed blit */
uint16 myPalette[256];
extern uint16_t display_dim565(uint16_t c);  /* software brightness */
static void set_palette(rgb_t *pal) {
    for (int i = 0; i < 256; i++) {
        uint16_t c = (pal[i].b >> 3) + ((pal[i].g >> 2) << 5) +
                     ((pal[i].r >> 3) << 11);
        myPalette[i] = display_dim565(c);
    }
}

static void clear(uint8 color) { display_clear(); }

static bitmap_t *lock_write(void) {
    myBitmap = bmp_createhw((uint8 *)fb, NES_SCREEN_WIDTH, NES_SCREEN_HEIGHT,
                            NES_SCREEN_WIDTH * 2);
    return myBitmap;
}

static void free_write(int num_dirties, rect_t *dirty_rects) {
    bmp_destroy(&myBitmap);
}

static void custom_blit(bitmap_t *bmp, int num_dirties, rect_t *dirty_rects) {
    xQueueSend(vidQueue, &bmp, 0);
    do_audio_frame();
}

viddriver_t sdlDriver = {
    "Retro Console TFT", init,      shutdown,   set_mode, set_palette,
    clear,               lock_write, free_write, custom_blit, false};

void osd_getvideoinfo(vidinfo_t *info) {
    info->default_width = NES_SCREEN_WIDTH;
    info->default_height = NES_SCREEN_HEIGHT;
    info->driver = &sdlDriver;
}

/* ---- input ---- */
static void osd_initinput(void) { controller_init(); }
static void osd_freeinput(void) {}

void osd_getinput(void) {
    const int ev[32] = {
        event_joypad1_up,     event_joypad1_down,  event_joypad1_left,
        event_joypad1_right,  event_joypad1_select, event_joypad1_start,
        event_joypad1_a,      event_joypad1_b,     event_state_save,
        event_state_load,     0, 0, 0, 0, 0, 0,
        0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    static int oldb = 0xffff;
    uint32_t b = controller_read_input();
    uint32_t chg = b ^ oldb;
    oldb = b;
    event_t evh;
    for (int x = 0; x < 16; x++) {
        if (chg & 1) {
            evh = event_get(ev[x]);
            if (evh) evh((b & 1) ? INP_STATE_BREAK : INP_STATE_MAKE);
        }
        chg >>= 1;
        b >>= 1;
    }
}

void osd_getmouse(int *x, int *y, int *button) {}

/* ---- init / shutdown ---- */
static int logprint(const char *string) { return printf("%s", string); }

int osd_init(void) {
    static bool videoUp = false;
    nofrendo_log_chain_logfunc(logprint);
    if (osd_init_sound()) return -1;
    display_init();  // recomputes framing + clears screen (safe every launch)
    if (!videoUp) {  // create the blit task/queue only once (re-launch reuses)
        vidQueue = xQueueCreate(1, sizeof(bitmap_t *));
        xTaskCreatePinnedToCore(&displayTask, "displayTask", 4096, NULL, 5,
                                NULL, 0);
        videoUp = true;
    }
    osd_initinput();
    return 0;
}

void osd_shutdown(void) {
    osd_stopsound();
    osd_freeinput();
}

char configfilename[] = "na";
int osd_main(int argc, char *argv[]) {
    config.filename = configfilename;
    return main_loop(argv[0], system_autodetect);
}

int osd_installtimer(int frequency, void *func, int funcsize, void *counter,
                     int countersize) {
    if (timer) return 0;  // reuse the existing frame timer across launches
    timer = xTimerCreate("nes", configTICK_RATE_HZ / frequency, pdTRUE, NULL,
                         func);
    xTimerStart(timer, 0);
    return 0;
}

/* ---- filename helpers ---- */
void osd_fullname(char *fullname, const char *shortname) {
    strncpy(fullname, shortname, PATH_MAX);
}

char *osd_newextension(char *string, char *ext) {
    size_t l = strlen(string);
    if (l >= 3) {
        string[l - 3] = ext[1];
        string[l - 2] = ext[2];
        string[l - 1] = ext[3];
    }
    return string;
}

int osd_makesnapname(char *filename, int len) { return -1; }
