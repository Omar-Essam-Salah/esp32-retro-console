#include "wifi_upload.h"

#include <SD.h>
#include <Update.h>
#include <WebServer.h>
#include <WiFi.h>

namespace wifiupload {

static const char *kRomDir = "/roms";

static WebServer server(80);
static bool running = false;
static File uploadFile;

// ---- OTA firmware update ----------------------------------------------------
// Flashes into whichever OTA app slot (ota_0/ota_1) isn't currently running
// (see default_8MB.csv in platformio.ini) and reboots into it on success.
// No rollback-on-bad-boot safety net is wired up (that needs its own
// sdkconfig work) -- a bad image still recovers the normal way, over USB.
static bool otaOk = false;
static String otaError;
static bool otaDone = false;
static uint32_t otaRebootAt = 0;

static bool isRomExtension(const String &low) {
    return low.endsWith(".nes") || low.endsWith(".gb") || low.endsWith(".gbc") ||
           low.endsWith(".sms") || low.endsWith(".gg") || low.endsWith(".md") ||
           low.endsWith(".gen") || low.endsWith(".bin");
}

// ---- HTML ------------------------------------------------------------------
static String pageHtml() {
    String h;
    h += "<!doctype html><html><head><meta charset=utf-8>";
    h += "<meta name=viewport content='width=device-width,initial-scale=1'>";
    h += "<title>Retro Console</title><style>";
    h += "body{font-family:system-ui,sans-serif;background:#0b0f1a;color:#e6e6e6;"
         "margin:0;padding:24px;}";
    h += "h1{color:#22d3ee;letter-spacing:2px}h2{color:#f472b6}";
    h += ".card{background:#131a2b;border:1px solid #22304d;border-radius:12px;"
         "padding:18px;margin:14px 0;max-width:640px}";
    h += "input[type=file]{color:#e6e6e6}button,input[type=submit]{background:#22d3ee;"
         "border:0;color:#04222a;font-weight:700;padding:10px 16px;border-radius:8px;"
         "cursor:pointer}";
    h += "a.del{color:#f87171;text-decoration:none;margin-left:10px}";
    h += "li{margin:6px 0}code{color:#fbbf24}";
    h += "</style></head><body>";
    h += "<h1>RETRO CONSOLE</h1><p>Upload games to your console over WiFi -- "
         "no need to pull the SD card.</p>";

    h += "<div class=card><h2>Upload games</h2>";
    h += "<form method=POST action=/upload enctype=multipart/form-data>";
    h += "<input type=file name=rom accept=.nes,.gb,.gbc,.sms,.gg,.md,.gen,.bin multiple required> ";
    h += "<input type=submit value=Upload></form>";
    h += "<p style='color:#8aa'><code>.nes</code> <code>.gb</code> "
         "<code>.gbc</code> <code>.sms</code> <code>.gg</code> <code>.md</code> "
         "<code>.gen</code> <code>.bin</code> -- pick "
         "several at once (most browsers let you ctrl/shift-click or drag a "
         "whole folder selection) and they'll upload one after another. They "
         "go straight to <code>/roms</code>.</p></div>";

    h += "<div class=card><h2>Games on the SD card</h2><ul>";
    File dir = SD.open(kRomDir);
    if (dir && dir.isDirectory()) {
        File f;
        while ((f = dir.openNextFile())) {
            if (!f.isDirectory()) {
                String n = f.name();
                String base = n.substring(n.lastIndexOf('/') + 1);
                String low = base;
                low.toLowerCase();
                if (isRomExtension(low)) {
                    h += "<li>" + base + " <span style='color:#667'>(" +
                         String((uint32_t)f.size() / 1024) + " KB)</span>";
                    h += "<a class=del href='/delete?f=" + base + "'>delete</a></li>";
                }
            }
            f.close();
        }
        dir.close();
    }
    h += "</ul></div>";

    h += "<div class=card><h2>Firmware update (OTA)</h2>";
    if (!otaError.isEmpty()) {
        h += "<p style='color:#f87171'>Last attempt failed: " + otaError +
             "</p>";
    }
    h += "<form method=POST action=/ota enctype=multipart/form-data "
         "onsubmit=\"return confirm('Flash this firmware.bin and reboot the "
         "console now?')\">";
    h += "<input type=file name=fw accept=.bin required> ";
    h += "<input type=submit value='Flash & Reboot'></form>";
    h += "<p style='color:#8aa'>Upload a <code>firmware.bin</code> built with "
         "<code>pio run</code>. The console reboots into it automatically. "
         "Test a low-risk build here first -- there's no auto-rollback yet, "
         "so a broken image still needs a normal USB reflash to recover.</p>"
         "</div>";

    h += "<p style='color:#556'>SSID <code>" + String(kSsid) +
         "</code> &middot; go back to the console when done.</p>";
    h += "</body></html>";
    return h;
}

static String otaResultHtml(bool ok, const String &err) {
    String h = "<!doctype html><html><head><meta charset=utf-8>";
    h += "<title>Retro Console</title><style>body{font-family:system-ui,"
         "sans-serif;background:#0b0f1a;color:#e6e6e6;padding:24px}</style>";
    h += "</head><body>";
    if (ok) {
        h += "<h1 style='color:#22d3ee'>Flashed</h1><p>Rebooting into the "
             "new firmware now...</p>";
    } else {
        h += "<h1 style='color:#f87171'>Update failed</h1><p>" + err +
             "</p><p>The console kept running the current firmware -- "
             "nothing was applied.</p>";
    }
    h += "<p><a style='color:#22d3ee' href='/'>Back</a></p></body></html>";
    return h;
}

// ---- handlers --------------------------------------------------------------
static void handleRoot() { server.send(200, "text/html", pageHtml()); }

static void handleUpload() {
    HTTPUpload &up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
        String name = up.filename;
        name = name.substring(name.lastIndexOf('/') + 1);
        String low = name;
        low.toLowerCase();
        if (!isRomExtension(low)) {
            // Unknown extension: don't silently force it into a .nes file
            // (that produced garbage entries for anything that wasn't
            // actually NES). Just skip writing it.
            uploadFile = File();
            return;
        }
        String path = String(kRomDir) + "/" + name;
        SD.remove(path);
        uploadFile = SD.open(path, FILE_WRITE);
    } else if (up.status == UPLOAD_FILE_WRITE) {
        if (uploadFile) uploadFile.write(up.buf, up.currentSize);
    } else if (up.status == UPLOAD_FILE_END) {
        if (uploadFile) uploadFile.close();
        // menu.cpp's cached index is "/roms/.gameindex" (this used to say
        // ".dircache", a stale name from an older per-directory-cache
        // design -- deleting the wrong file meant uploads never actually
        // invalidated the index at all). Takes effect on the console's next
        // boot / re-index, not instantly mid-session.
        SD.remove(String(kRomDir) + "/.gameindex");
    }
}

static void handleUploadDone() {
    server.sendHeader("Location", "/");
    server.send(303);
}

static void handleDelete() {
    if (server.hasArg("f")) {
        String f = server.arg("f");
        if (f.indexOf("..") < 0) SD.remove(String(kRomDir) + "/" + f);
        SD.remove(String(kRomDir) + "/.gameindex");  // force menu rescan (see handleUpload)
    }
    server.sendHeader("Location", "/");
    server.send(303);
}

static void handleOtaUpload() {
    HTTPUpload &up = server.upload();
    if (up.status == UPLOAD_FILE_START) {
        otaOk = false;
        otaError = "";
        // Cheap sanity check before committing to a flash write: every valid
        // ESP32 app image starts with the 0xE9 magic byte.
        if (up.currentSize > 0 && up.buf[0] != 0xE9) {
            otaError = "Not a firmware image (missing 0xE9 header) -- did "
                       "you pick the right .bin?";
            return;
        }
        if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            otaError = Update.errorString();
        }
    } else if (up.status == UPLOAD_FILE_WRITE) {
        // If START already failed (bad header / Update.begin() error),
        // otaError is set and Update was never begun -- skip writing into it.
        if (otaError.isEmpty() &&
            Update.write(up.buf, up.currentSize) != up.currentSize) {
            otaError = Update.errorString();
        }
    } else if (up.status == UPLOAD_FILE_END) {
        if (otaError.isEmpty()) {
            if (Update.end(true)) {
                otaOk = true;
            } else {
                otaError = Update.errorString();
            }
        }
    } else if (up.status == UPLOAD_FILE_ABORTED) {
        Update.abort();
        otaError = "Upload aborted";
    }
}

static void handleOtaDone() {
    server.send(200, "text/html", otaResultHtml(otaOk, otaError));
    if (otaOk) {
        otaDone = true;
        otaRebootAt = millis() + 800;  // give the response time to flush
    }
}

// ---- lifecycle -------------------------------------------------------------
void start() {
    if (running) return;
    WiFi.mode(WIFI_AP);
    WiFi.softAP(kSsid, kPass);
    server.on("/", HTTP_GET, handleRoot);
    server.on("/upload", HTTP_POST, handleUploadDone, handleUpload);
    server.on("/delete", HTTP_GET, handleDelete);
    server.on("/ota", HTTP_POST, handleOtaDone, handleOtaUpload);
    server.begin();
    running = true;
}

void stop() {
    if (!running) return;
    server.stop();
    WiFi.softAPdisconnect(true);
    WiFi.mode(WIFI_OFF);
    running = false;
}

void handle() {
    if (!running) return;
    server.handleClient();
    // Reboot into the freshly-flashed image once the success page has had a
    // moment to reach the browser (done outside the handler itself so the
    // HTTP response is fully sent first).
    if (otaDone && (int32_t)(millis() - otaRebootAt) >= 0) {
        otaDone = false;
        ESP.restart();
    }
}

bool isRunning() { return running; }

String ipAddress() {
    return running ? WiFi.softAPIP().toString() : String("-");
}

}  // namespace wifiupload
