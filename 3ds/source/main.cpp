// 3DS entry point: owns the hardware (screens, buttons, touch, keyboard,
// sockets) and runs the platform-independent App.
#include <3ds.h>
#include <malloc.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include <exception>

#include "app.h"
#include "http.h"
#include "version.h"

#include <memory>
#include <functional>
#include <vector>

#include <sys/stat.h>
#include <ctime>

using namespace anki;

extern "C" u32 __ctru_heap_size;

// The default 32 KB main-thread stack is too small for HTML layout and SQLite.
extern "C" {
#ifdef CLAMSHELL_ANKI
// Anki's backend (Rust) runs on this thread and needs a deep stack, e.g. during sync.
u32 __stacksize__ = 0x400000;
#else
u32 __stacksize__ = 0x80000;
#endif
}

namespace {

// Before the rename to Clamshell the app kept its files in sdmc:/3ds/anki3ds.
// Move them over once, so an update keeps the collection, images and settings.
void migrate_old_folder() {
    struct stat st;
    const char* old_dir = "sdmc:/3ds/anki3ds";
    const char* new_dir = "sdmc:/3ds/" APP_ID;
    if (stat(new_dir, &st) != 0 && stat(old_dir, &st) == 0) rename(old_dir, new_dir);
}


u32* g_soc_buffer = nullptr;
bool g_soc_up = false;
bool g_restart_after_exit = false;  // an update was installed: start it once the app has closed
std::string g_pending_3dsx;         // a downloaded 3dsx to swap in once romfs has let go of this one

#ifdef CLAMSHELL_ANKI
extern "C" {
extern int __system_argc;
extern char** __system_argv;
}

// The 3dsx this copy was started from (Homebrew Launcher), or "" if unknown.
std::string own_3dsx_path() {
    if (__system_argc < 1 || !__system_argv || !__system_argv[0]) return "";
    std::string p = __system_argv[0];
    if (p.compare(0, 6, "sdmc:/") != 0 || p.size() < 6 || p.compare(p.size() - 5, 5, ".3dsx") != 0) return "";
    return p;
}

// Streams the download straight into the 3DS's title installer (AM), as FBI does.
bool install_cia(const std::string& url, size_t size, const std::function<bool(size_t, size_t)>& progress,
                 std::string& err) {
    if (R_FAILED(amInit())) {
        err = "Couldn't start the 3DS's title installer.";
        return false;
    }
    Handle cia = 0;
    Result r = AM_StartCiaInstall(MEDIATYPE_SD, &cia);
    if (R_FAILED(r)) {
        char b[80];
        snprintf(b, sizeof b, "Couldn't start installing (error %08lX).", (unsigned long)r);
        err = b;
        amExit();
        return false;
    }
    u64 offset = 0;
    std::vector<char> buf;
    const size_t CHUNK = 256 * 1024;
    buf.reserve(CHUNK);
    // why a write failed: http_get would otherwise report it as "cancelled"
    std::string write_err;
    auto flush = [&]() -> bool {
        size_t at = 0;
        while (at < buf.size()) {  // the installer may take less than it's given
            u32 written = 0;
            Result w = FSFILE_Write(cia, &written, offset, buf.data() + at, (u32)(buf.size() - at), 0);
            if (R_FAILED(w) || written == 0) {
                char b[96];
                snprintf(b, sizeof b, "Couldn't write the update at %.1f MB (error %08lX).", offset / 1048576.0,
                         (unsigned long)w);
                write_err = b;
                return false;
            }
            offset += written;
            at += written;
        }
        buf.clear();
        return true;
    };
    HttpResponse resp;
    bool ok = http_get(
        url, {{"Accept", "application/octet-stream"}}, resp, err,
        [&](const char* d, size_t n) {
            buf.insert(buf.end(), d, d + n);
            return buf.size() < CHUNK || flush();
        },
        [&](size_t done, size_t total) { return progress(done, total ? total : size); });
    if (!ok && !write_err.empty()) err = write_err;
    if (ok && resp.status != 200) {
        ok = false;
        err = "The download failed (HTTP " + std::to_string(resp.status) + ").";
    }
    if (ok && !(ok = flush())) err = write_err;
    if (ok && size && offset != size) {
        ok = false;
        err = "The download stopped early. Try again.";
    }
    if (ok) {
        progress(size, size);  // "Installing…"
        r = AM_FinishCiaInstall(cia);
        if (R_FAILED(r)) {
            char b[80];
            snprintf(b, sizeof b, "The 3DS didn't accept the update (error %08lX).", (unsigned long)r);
            err = b;
            ok = false;
        }
    } else {
        AM_CancelCIAInstall(cia);
    }
    amExit();
    return ok;
}

// Downloads next to the running 3dsx, then swaps it in.
bool replace_3dsx(const std::string& path, const std::string& url, size_t size,
                  const std::function<bool(size_t, size_t)>& progress, std::string& err) {
    std::string tmp = path + ".new", old = path + ".old";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) {
        err = "Couldn't write to the SD card.";
        return false;
    }
    size_t got = 0;
    HttpResponse resp;
    bool write_failed = false;
    bool ok = http_get(
        url, {{"Accept", "application/octet-stream"}}, resp, err,
        [&](const char* d, size_t n) {
            got += n;
            write_failed = fwrite(d, 1, n, f) != n;
            return !write_failed;
        },
        [&](size_t done, size_t total) { return progress(done, total ? total : size); });
    if (write_failed) err = "Couldn't write the update to the SD card (is it full?).";
    if (fclose(f) != 0) ok = false;
    if (ok && resp.status != 200) {
        ok = false;
        err = "The download failed (HTTP " + std::to_string(resp.status) + ").";
    }
    if (ok && size && got != size) {
        ok = false;
        err = "The download stopped early. Try again.";
    }
    if (!ok) {
        if (err.empty()) err = "Couldn't write to the SD card.";
        remove(tmp.c_str());
        return false;
    }
    progress(size, size);
    // romfs keeps the running 3dsx open, so it can't be renamed yet: swap it as the app closes
    g_pending_3dsx = path;
    return true;
}

// Puts the downloaded 3dsx (path + ".new") in place of the old one. Only once
// romfs is closed: until then the running 3dsx is open and can't be renamed.
void swap_in_3dsx(const std::string& path) {
    std::string tmp = path + ".new", old = path + ".old";
    remove(old.c_str());
    // FAT's rename won't replace a file: move the old one aside first
    struct stat st;
    bool had = stat(path.c_str(), &st) == 0;
    if ((had && rename(path.c_str(), old.c_str()) != 0) || rename(tmp.c_str(), path.c_str()) != 0) {
        if (had) rename(old.c_str(), path.c_str());
        if (FILE* f = fopen("sdmc:/3ds/" APP_ID "/log.txt", "ab")) {
            fprintf(f, "Update failed: couldn't replace %s with the download (%s).\n", path.c_str(), tmp.c_str());
            fclose(f);
        }
        return;
    }
    remove(old.c_str());
}
#endif

// Converts a 0xAARRGGBB canvas into the 3DS framebuffer layout: BGR8, rotated
// 90 degrees (each framebuffer "row" is a screen column, bottom-to-top).
void blit(const Canvas& c, gfxScreen_t screen, gfx3dSide_t side = GFX_LEFT) {
    u16 fbw, fbh;  // fbw = 240 (screen height), fbh = 400/320 (screen width)
    u8* fb = gfxGetFramebuffer(screen, side, &fbw, &fbh);
    const int sw = c.width(), sh = c.height();
    const uint32_t* px = c.data();
    for (int x = 0; x < sw && x < fbh; x++) {
        u8* col = fb + (size_t)x * fbw * 3;
        for (int y = 0; y < sh && y < fbw; y++) {
            uint32_t p = px[(size_t)y * sw + x];
            u8* d = col + (size_t)(fbw - 1 - y) * 3;
            d[0] = p & 0xFF;
            d[1] = (p >> 8) & 0xFF;
            d[2] = (p >> 16) & 0xFF;
        }
    }
}

// Interface sounds (app/sfx.h) through the DSP. Made once, in linear memory
// the DSP can read; each plays on the next of four channels so quick presses
// overlap rather than cut each other off. Needs sdmc:/3ds/dspfirm.cdc (DSP1).
static bool g_ndsp_up = false;
static struct SfxBuf { int16_t* data = nullptr; u32 n = 0; } g_sfx[(int)Sfx::Count];
static ndspWaveBuf g_wave[4];
static int g_next_chn = 0;
static const int SFX_CHN0 = 8;  // channels 8..11

static bool sounds_start() {
    if (g_ndsp_up) return true;
    if (R_FAILED(ndspInit())) return false;
    g_ndsp_up = true;
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    for (int i = 0; i < 4; i++) {
        int ch = SFX_CHN0 + i;
        ndspChnReset(ch);
        ndspChnSetInterp(ch, NDSP_INTERP_LINEAR);
        ndspChnSetRate(ch, SFX_RATE);
        ndspChnSetFormat(ch, NDSP_FORMAT_MONO_PCM16);
        float mix[12] = {0};
        mix[0] = mix[1] = 1.0f;
        ndspChnSetMix(ch, mix);
    }
    for (int i = 0; i < (int)Sfx::Count; i++) {
        std::vector<int16_t> pcm = make_sfx((Sfx)i);
        if (pcm.empty()) continue;
        auto* buf = (int16_t*)linearAlloc(pcm.size() * sizeof(int16_t));
        if (!buf) continue;
        memcpy(buf, pcm.data(), pcm.size() * sizeof(int16_t));
        DSP_FlushDataCache(buf, pcm.size() * sizeof(int16_t));
        g_sfx[i] = {buf, (u32)pcm.size()};
    }
    return true;
}

static void sounds_play(Sfx s) {
    if (!g_ndsp_up) return;
    const SfxBuf& b = g_sfx[(int)s];
    if (!b.data) return;
    int i = g_next_chn;
    g_next_chn = (g_next_chn + 1) % 4;
    ndspChnWaveBufClear(SFX_CHN0 + i);
    ndspWaveBuf& w = g_wave[i];
    memset(&w, 0, sizeof w);
    w.data_vaddr = b.data;
    w.nsamples = b.n;
    ndspChnWaveBufAdd(SFX_CHN0 + i, &w);
}

static void sounds_stop() {
    if (!g_ndsp_up) return;
    ndspExit();
    g_ndsp_up = false;
    for (auto& b : g_sfx) {
        if (b.data) linearFree(b.data);
        b = {};
    }
}

class Platform3ds : public Platform {
public:
    bool start_sounds() override { return sounds_start(); }
    void play(Sfx s) override { sounds_play(s); }
    std::string data_dir() override { return "sdmc:/3ds/" APP_ID; }
    std::string fonts_dir() override { return "romfs:/fonts"; }

    bool keyboard(const std::string& hint, const std::string& initial, bool password, std::string& out) override {
        SwkbdState kb;
        swkbdInit(&kb, SWKBD_TYPE_WESTERN, 2, 256);
        swkbdSetHintText(&kb, hint.c_str());
        swkbdSetInitialText(&kb, initial.c_str());
        swkbdSetValidation(&kb, SWKBD_NOTEMPTY_NOTBLANK, 0, 0);
        if (password) swkbdSetPasswordMode(&kb, SWKBD_PASSWORD_HIDE_DELAY);
        swkbdSetFeatures(&kb, SWKBD_DARKEN_TOP_SCREEN);
        char buf[512] = {0};
        SwkbdButton b = swkbdInputText(&kb, buf, sizeof buf);
        if (b != SWKBD_BUTTON_CONFIRM) return false;
        out = buf;
        // trim
        while (!out.empty() && out.back() == ' ') out.pop_back();
        while (!out.empty() && out.front() == ' ') out.erase(0, 1);
        return true;
    }

    void present(const Canvas& top, const Canvas& bottom) override {
        // progress screens (syncing, loading) are flat: the same to both eyes in 3D
        blit(top, GFX_TOP, GFX_LEFT);
        if (gfxIs3D()) blit(top, GFX_TOP, GFX_RIGHT);
        blit(bottom, GFX_BOTTOM);
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
        // keep the console responsive to HOME/power during long operations
        aptMainLoop();
    }

    int64_t local_clock_ms() override {
        // osGetTime: milliseconds since 1900-01-01 in the console's local time.
        return (int64_t)osGetTime() - 2208988800000LL;
    }

    bool net_up(std::string& err) override {
        if (g_soc_up) return true;
        u32 wifi = 0;
        if (R_SUCCEEDED(ACU_GetWifiStatus(&wifi)) && wifi == 0) {
            err = "Wi-Fi isn't connected. Check the wireless switch and your internet settings.";
            return false;
        }
        const u32 size = 0x100000;
        if (!g_soc_buffer) g_soc_buffer = (u32*)memalign(0x1000, size);
        if (!g_soc_buffer || R_FAILED(socInit(g_soc_buffer, size))) {
            err = "Couldn't start networking.";
            return false;
        }
        g_soc_up = true;
        return true;
    }

    void net_down() override {
        if (g_soc_up) {
            socExit();
            g_soc_up = false;
        }
    }

#ifdef CLAMSHELL_ANKI
    // Installed from a CIA: the release's CIA, through AM. Started from the
    // Homebrew Launcher: its 3dsx, replaced on the SD card.
    static bool installed_title() {
#ifdef ANKI3DS_SELFTEST
        return false;  // emulators start a 3dsx without the Homebrew Launcher, so it looks installed
#else
        return !envIsHomebrew();
#endif
    }
    std::string update_asset() override {
        if (installed_title()) return "clamshell.cia";
#ifdef ANKI3DS_SELFTEST
        return "clamshell.3dsx";  // started from a computer's folder by the emulator: still check
#endif
        return own_3dsx_path().empty() ? "" : "clamshell.3dsx";
    }
    bool install_update(const std::string& url, size_t size, const std::function<bool(size_t, size_t)>& progress,
                        std::string& err) override {
        if (installed_title()) return install_cia(url, size, progress, err);
        std::string path = own_3dsx_path();
#ifdef ANKI3DS_SELFTEST
        if (path.empty()) path = "sdmc:/3ds/clamshell-selftest.3dsx";
#endif
        if (path.empty()) {
            err = "Couldn't tell where this copy of Clamshell is on the SD card.";
            return false;
        }
        return replace_3dsx(path, url, size, progress, err);
    }
    bool restart_after_exit() override {
        if (!installed_title()) return false;
        g_restart_after_exit = true;
        return true;
    }
#endif
};

#ifdef ANKI3DS_SELFTEST
// Reads the framebuffer back (undoing the rotation) so screenshots show what
// the console actually displays.
Canvas readback(gfxScreen_t screen, int sw) {
    u16 fbw, fbh;
    u8* fb = gfxGetFramebuffer(screen, GFX_LEFT, &fbw, &fbh);
    Canvas c(sw, 240);
    for (int x = 0; x < sw; x++)
        for (int y = 0; y < 240; y++) {
            u8* d = fb + ((size_t)x * fbw + (fbw - 1 - y)) * 3;
            c.data()[(size_t)y * sw + x] = rgba(d[2], d[1], d[0]);
        }
    return c;
}

class SelftestPlatform : public Platform3ds {
public:
    std::vector<std::string> typed;
    bool keyboard(const std::string&, const std::string&, bool, std::string& out) override {
        if (typed.empty()) return false;
        out = typed.front();
        typed.erase(typed.begin());
        return true;
    }
};
#endif

}  // namespace

#ifndef ANKI3DS_SELFTEST
// Buttons and touch are read every 4 ms on a high-priority thread, and
// presses are kept until the app's next frame takes them. A frame that is
// busy (laying out a card, say) would otherwise miss a press released before
// it ended, and the button would seem to need pressing twice.
class InputThread {
public:
    InputThread() {
        LightLock_Init(&lock_);
        s32 prio = 0x30;
        svcGetThreadPriority(&prio, CUR_THREAD_HANDLE);
        thread_ = threadCreate(entry, this, 16 * 1024, prio > 0x19 ? prio - 1 : prio, -2, false);
    }
    ~InputThread() {
        stop_ = true;
        if (thread_) {
            threadJoin(thread_, U64_MAX);
            threadFree(thread_);
        }
    }
    Input take() {
        if (!thread_) scan();  // no thread: read now
        LightLock_Lock(&lock_);
        Input in;
        in.down = map(down_) | (map(repeat_) & (K_UP | K_DOWN | K_PAD_UP | K_PAD_DOWN));  // up/down repeat in menus
        in.held = map(held_);
        in.touching = (held_ & KEY_TOUCH) != 0;
        in.touch_down = touch_down_;
        in.tx = touch_down_ ? down_x_ : x_;
        in.ty = touch_down_ ? down_y_ : y_;
        in.scroll = scroll_;
        in.scroll_x = scroll_x_;
        in.stick_x = stick_x_;
        in.stick_y = stick_y_;
        down_ = repeat_ = 0;
        touch_down_ = false;
        LightLock_Unlock(&lock_);
        return in;
    }

private:
    static uint32_t map(u32 k) {
        uint32_t m = 0;
        if (k & KEY_A) m |= K_A;
        if (k & KEY_B) m |= K_B;
        if (k & KEY_X) m |= K_X;
        if (k & KEY_Y) m |= K_Y;
        if (k & KEY_L) m |= K_L;
        if (k & KEY_R) m |= K_R;
        if (k & KEY_ZL) m |= K_ZL;
        if (k & KEY_ZR) m |= K_ZR;
        if (k & KEY_DUP) m |= K_UP;
        if (k & KEY_DDOWN) m |= K_DOWN;
        if (k & KEY_DLEFT) m |= K_LEFT;
        if (k & KEY_DRIGHT) m |= K_RIGHT;
        if (k & KEY_START) m |= K_START;
        if (k & KEY_SELECT) m |= K_SELECT;
        if (k & (KEY_CPAD_UP | KEY_CSTICK_UP)) m |= K_PAD_UP;
        if (k & (KEY_CPAD_DOWN | KEY_CSTICK_DOWN)) m |= K_PAD_DOWN;
        if (k & (KEY_CPAD_LEFT | KEY_CSTICK_LEFT)) m |= K_PAD_LEFT;
        if (k & (KEY_CPAD_RIGHT | KEY_CSTICK_RIGHT)) m |= K_PAD_RIGHT;
        return m;
    }
    static void entry(void* self) {
        auto* t = (InputThread*)self;
        while (!t->stop_) {
            t->scan();
            svcSleepThread(4 * 1000000LL);
        }
    }
    void scan() {
        hidScanInput();
        u32 down = hidKeysDown(), held = hidKeysHeld(), repeat = hidKeysDownRepeat();
        touchPosition tp{};
        if (held & KEY_TOUCH) hidTouchRead(&tp);
        circlePosition cp, cs;
        hidCircleRead(&cp);
        hidCstickRead(&cs);
        int scroll = 0, scroll_x = 0;
        if (cp.dy > 20 || cp.dy < -20) scroll = -cp.dy / 12;
        if (cs.dy > 20 || cs.dy < -20) scroll += -cs.dy / 12;
        if (cp.dx > 20 || cp.dx < -20) scroll_x = cp.dx / 12;
        if (cs.dx > 20 || cs.dx < -20) scroll_x += cs.dx / 12;
        LightLock_Lock(&lock_);
        down_ |= down & ~KEY_TOUCH;
        repeat_ |= repeat;
        held_ = held;
        if (held & KEY_TOUCH) {
            x_ = tp.px;
            y_ = tp.py;
            if ((down & KEY_TOUCH) && !touch_down_) {
                touch_down_ = true;
                down_x_ = tp.px;
                down_y_ = tp.py;
            }
        }
        scroll_ = scroll;
        scroll_x_ = scroll_x;
        // the ring follows whichever stick is pushed further (C-stick: one-handed on the right)
        bool c_further = cs.dx * cs.dx + cs.dy * cs.dy > cp.dx * cp.dx + cp.dy * cp.dy;
        stick_x_ = c_further ? cs.dx : cp.dx;
        stick_y_ = c_further ? cs.dy : cp.dy;
        LightLock_Unlock(&lock_);
    }
    LightLock lock_;
    Thread thread_ = nullptr;
    volatile bool stop_ = false;
    u32 down_ = 0, repeat_ = 0, held_ = 0;
    bool touch_down_ = false;
    int x_ = 0, y_ = 0, down_x_ = 0, down_y_ = 0, scroll_ = 0, scroll_x_ = 0, stick_x_ = 0, stick_y_ = 0;
};
#endif

// Big pixel buffers from libctru's linear heap (see canvas.h), which has tens
// of megabytes free that nothing else here uses. libctru's linear allocator
// takes no lock and cards are prepared on another thread, hence this one.
static LightLock g_linear_lock;
static void* linear_big_alloc(size_t bytes) {
    LightLock_Lock(&g_linear_lock);
    void* p = nullptr;
    if (linearSpaceFree() > bytes + 4 * 1024 * 1024) p = linearMemAlign(bytes, 16);  // keep some for the system
    LightLock_Unlock(&g_linear_lock);
    return p;
}
static void linear_big_free(void* p) {
    LightLock_Lock(&g_linear_lock);
    linearFree(p);
    LightLock_Unlock(&g_linear_lock);
}
static void use_linear_heap() {
    LightLock_Init(&g_linear_lock);
    g_big_alloc = linear_big_alloc;
    g_big_free = linear_big_free;
}

// When something can't go on (Anki's backend panicking, memory running out, an
// uncaught C++ exception), abort() is called. Left alone, that frees the heap
// under libctru's own threads and the console shows a crash screen with no
// clue why. Instead: note what happened in crash.txt with the last timings,
// say so on screen, and end the process at once.
static App* g_app = nullptr;
static u32 g_main_thread = 0;

[[noreturn]] static void fatal(const char* why) {
    static bool once = false;
    if (!once) {
        once = true;
        if (g_app) g_app->flush_logs();
        if (FILE* f = fopen("sdmc:/3ds/" APP_ID "/crash.txt", "a")) {
            fprintf(f, "%lld app stopped: %s (heap %u bytes in use)\n", (long long)time(nullptr), why,
                    (unsigned)mallinfo().uordblks);
            fclose(f);
        }
        u32 me = 0;
        svcGetThreadId(&me, CUR_THREAD_HANDLE);
        // the error screen is an applet, which only the main thread can start
        if (me != g_main_thread) svcExitProcess();
        errorConf err;
        errorInit(&err, ERROR_TEXT_WORD_WRAP, CFG_LANGUAGE_EN);
        errorText(&err,
                  "Clamshell hit a problem and has to close. Answers saved before this are kept. "
                  "Details are in sdmc:/3ds/clamshell/crash.txt.");
        errorDisp(&err);
    }
    svcExitProcess();
    for (;;) {}
}

extern "C" [[noreturn]] void __wrap_abort(void) { fatal("abort"); }

#ifdef ANKI3DS_SELFTEST
// Runs sdmc:/3ds/clamshell/selftest.txt (same commands as host/sim.cpp) and
// writes screenshots + selftest.log, then exits.
int main() {
    osSetSpeedupEnable(true);
    APT_SetAppCpuTimeLimit(80);
    gfxInitDefault();
    use_linear_heap();
    romfsInit();
    psInit();
    acInit();
    SelftestPlatform pf;
    migrate_old_folder();
    std::string dir = pf.data_dir();
    App app(pf);
    app.init();
    {
        char line[160];
        snprintf(line, sizeof line, "start: heap %u MB, %u MB in use, linear %u MB free, workers on cores %d and %d",
                 (unsigned)(__ctru_heap_size >> 20), (unsigned)(mallinfo().uordblks >> 20),
                 (unsigned)(linearSpaceFree() >> 20), app.worker_core(), app.prep_core());
        app.note(line);
    }
    FILE* log = fopen((dir + "/selftest.log").c_str(), "w");
    auto logf = [&](const std::string& s) {
        if (log) { fprintf(log, "%s\n", s.c_str()); fflush(log); }
    };
    auto show = [&]() {
        blit(app.top, GFX_TOP);
        blit(app.bottom, GFX_BOTTOM);
        gfxFlushBuffers();
        gfxSwapBuffers();
        gspWaitForVBlank();
    };
    Input idle;
    app.frame(idle);
    show();
    logf("started");
    FILE* sf = fopen((dir + "/selftest.txt").c_str(), "r");
    char linebuf[512];
    struct K { const char* n; uint32_t k; } keys[] = {{"A", K_A}, {"B", K_B}, {"X", K_X}, {"Y", K_Y}, {"L", K_L}, {"R", K_R},
        {"UP", K_UP}, {"DOWN", K_DOWN}, {"LEFT", K_LEFT}, {"RIGHT", K_RIGHT}, {"START", K_START}, {"SELECT", K_SELECT}, {"ZR", K_ZR}, {"ZL", K_ZL}};
    auto keyof = [&](const std::string& n) -> uint32_t { for (auto& k : keys) if (n == k.n) return k.k; return 0; };
    while (sf && fgets(linebuf, sizeof linebuf, sf) && aptMainLoop()) {
        std::string line = linebuf;
        while (!line.empty() && (line.back() == '\n' || line.back() == '\r')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        // let background work (a card being prepared, an answer saving) finish first
        for (int i = 0; i < 1200 && app.busy(); i++) {
            app.frame(idle);
            show();
        }
        std::string cmd = line.substr(0, line.find(' '));
        std::string arg = line.find(' ') == std::string::npos ? "" : line.substr(line.find(' ') + 1);
        u64 t0 = osGetTime();
        if (cmd == "key") {
            Input in;
            in.down = in.held = keyof(arg);
            app.frame(in);
            show();
            app.frame(idle);
            show();
        } else if (cmd == "hold") {
            // hold <key> <frames> [stick x] [stick y]: press, hold (circle pad there), let go
            int n = 0, sx = 0, sy = 0;
            char kb[16] = {0};
            sscanf(arg.c_str(), "%15s %d %d %d", kb, &n, &sx, &sy);
            for (int i = 0; i < n; i++) {
                Input in;
                in.held = keyof(kb);
                if (i == 0) in.down = in.held;
                in.stick_x = sx;
                in.stick_y = sy;
                app.frame(in);
                show();
            }
            app.frame(idle);  // let go
            show();
        } else if (cmd == "touch") {
            Input in;
            sscanf(arg.c_str(), "%d %d", &in.tx, &in.ty);
            in.touch_down = in.touching = true;
            app.frame(in);
            show();
            app.frame(idle);
            show();
        } else if (cmd == "drag") {
            int x1, y1, x2, y2, n = 20;
            if (sscanf(arg.c_str(), "%d %d %d %d %d", &x1, &y1, &x2, &y2, &n) < 4) continue;
            for (int i = 0; i <= n; i++) {
                Input in;
                in.touching = true;
                in.touch_down = i == 0;
                in.tx = x1 + (x2 - x1) * i / n;
                in.ty = y1 + (y2 - y1) * i / n;
                app.frame(in);
                show();
            }
            app.frame(idle);
            show();
        } else if (cmd == "type") {
            pf.typed.push_back(arg);
        } else if (cmd == "select") {
            app.debug_select(arg);
            app.frame(idle);
            show();
        } else if (cmd == "frames") {
            for (int i = 0; i < atoi(arg.c_str()); i++) { app.frame(idle); show(); }
        } else if (cmd == "shot" || cmd == "holdshot") {
            // holdshot <key> <frames> <stick x> <stick y> <name>: a screenshot while still holding, then let go
            Input in = idle;
            std::string name = arg;
            if (cmd == "holdshot") {
                char kb[16] = {0}, nb[64] = {0};
                int n = 0, sx = 0, sy = 0;
                sscanf(arg.c_str(), "%15s %d %d %d %63s", kb, &n, &sx, &sy, nb);
                name = nb;
                in.held = keyof(kb);
                in.stick_x = sx;
                in.stick_y = sy;
                for (int i = 0; i < n; i++) {
                    in.down = i == 0 ? in.held : 0;
                    app.frame(in);
                    show();
                }
                in.down = 0;
            }
            // let animations finish (screen transitions, confetti) so shots are steady
            for (int i = 0; i < 240 && app.animating(); i++) {
                app.frame(in);
                show();
            }
            app.dirty = true;
            app.frame(in);
            show();
            show();  // both buffers now hold this frame
            Canvas top = readback(GFX_TOP, 400), bot = readback(GFX_BOTTOM, 320);
            Canvas out(400, 490, rgba(40, 40, 46));
            for (int y = 0; y < 240; y++)
                for (int x = 0; x < 400; x++) out.data()[(size_t)y * 400 + x] = top.data()[(size_t)y * 400 + x];
            for (int y = 0; y < 240; y++)
                for (int x = 0; x < 320; x++) out.data()[(size_t)(y + 250) * 400 + x + 40] = bot.data()[(size_t)y * 320 + x];
            out.save_png(dir + "/shot-" + name + ".png");
            if (cmd == "holdshot") {
                app.frame(idle);  // let go
                show();
            }
        }
        // heap in use, to watch for leaks and headroom
        struct mallinfo mi = mallinfo();
        logf(line + "  (" + std::to_string(osGetTime() - t0) + " ms, heap " +
             std::to_string(mi.uordblks / (1024 * 1024)) + " of " + std::to_string(__ctru_heap_size / (1024 * 1024)) +
             " MB used)");
    }
    if (sf) fclose(sf);
    logf("done");
    if (log) fclose(log);
    pf.net_down();
    acExit();
    psExit();
    sounds_stop();
    romfsExit();
    gfxExit();
    return 0;
}
#else
int main() {
    osSetSpeedupEnable(true);  // New 3DS: 804 MHz + extra cache
    // let the app's background threads use core 1 (the system keeps the rest)
    APT_SetAppCpuTimeLimit(80);
    svcGetThreadId(&g_main_thread, CUR_THREAD_HANDLE);
    std::set_terminate([] {
        const char* what = "uncaught exception";
        static std::string text;
        if (auto e = std::current_exception()) {
            try {
                std::rethrow_exception(e);
            } catch (const std::exception& x) {
                text = std::string("uncaught exception: ") + x.what();
                what = text.c_str();
            } catch (...) {
            }
        }
        fatal(what);
    });
    gfxInitDefault();
    use_linear_heap();
    romfsInit();
    psInit();
    acInit();
    // in input scans, every 4 ms (InputThread): first repeat after ~330 ms, then every ~100 ms
    hidSetRepeatParameters(83, 25);

    Platform3ds pf;
    migrate_old_folder();
    auto app_owner = std::make_unique<App>(pf);
    App& app = *app_owner;
    g_app = &app;
    app.init();
    {
        char line[160];
        snprintf(line, sizeof line, "start: heap %u MB, %u MB in use, linear %u MB free, workers on cores %d and %d",
                 (unsigned)(__ctru_heap_size >> 20), (unsigned)(mallinfo().uordblks >> 20),
                 (unsigned)(linearSpaceFree() >> 20), app.worker_core(), app.prep_core());
        app.note(line);
    }
    // closing the lid (sleep) or opening the HOME Menu pauses the answer timer
    static aptHookCookie apt_cookie;
    aptHook(
        &apt_cookie,
        [](APT_HookType type, void* param) {
            App* a = (App*)param;
            if (type == APTHOOK_ONSLEEP || type == APTHOOK_ONSUSPEND) a->on_pause();
            else if (type == APTHOOK_ONWAKEUP || type == APTHOOK_ONRESTORE) a->on_resume();
        },
        &app);

    // ZL, ZR and the C-stick come from ir:rst on a New 3DS. hidInit starts it,
    // but quietly carries on without them if that fails, so check, say why in
    // the log, and try again now and then (a few seconds' worth)
    bool new3ds = false;
    APT_CheckNew3DS(&new3ds);
    int irrst_tries = new3ds && !irrstSharedMem ? 20 : 0;
    Result irrst_last = 0;
    uint32_t irrst_frame = 0;
    if (irrst_tries) app.note("ZL, ZR and the C-stick weren't connected at start; trying again");

    InputThread input;
    Input prev;
    uint32_t shown_draws = app.draws - 1;
    bool second_copy = true;
    // 3D: on while the slider is up; the deck list's scene sits behind the screen
    bool stereo_on = false;
    int shown_depth = 0;
    Canvas eye_left, eye_right;
    while (aptMainLoop()) {
        if (irrst_tries > 0 && irrst_frame++ % 30 == 0) {
            Result r = irrstInit();
            char line[120];
            if (R_SUCCEEDED(r) && irrstSharedMem) {
                irrst_tries = 0;
                app.note("ZL, ZR and the C-stick are connected");
            } else if (--irrst_tries == 0 || r != irrst_last) {
                snprintf(line, sizeof line, "Couldn't connect ZL, ZR and the C-stick (error %08lX)", (unsigned long)r);
                app.note(line);
            }
            irrst_last = r;
        }
        Input in = input.take();
        int depth = (int)std::lround(osGet3DSliderState() * 20);  // in steps, so a resting slider doesn't redraw
        app.set_stereo_depth(depth / 20.0f);
        if (!app.frame(in)) break;
        if ((depth > 0) != stereo_on) {
            stereo_on = depth > 0;
            gfxSet3D(stereo_on);
            shown_draws = app.draws - 1;  // both eyes need drawing
        }
        if (depth != shown_depth) {
            shown_depth = depth;
            shown_draws = app.draws - 1;
        }
        // Copying the canvases to the screens costs a few milliseconds a
        // frame: only after a change, and once more for the second buffer.
        if (app.draws != shown_draws || second_copy) {
            second_copy = app.draws != shown_draws;
            shown_draws = app.draws;
            if (stereo_on && app.stereo(depth / 20.0f, eye_left, eye_right)) {
                blit(eye_left, GFX_TOP, GFX_LEFT);
                blit(eye_right, GFX_TOP, GFX_RIGHT);
            } else {
                blit(app.top, GFX_TOP, GFX_LEFT);
                if (stereo_on) blit(app.top, GFX_TOP, GFX_RIGHT);
            }
            blit(app.bottom, GFX_BOTTOM);
            gfxFlushBuffers();
        }
        gfxSwapBuffers();
        gspWaitForVBlank();
        prev = in;
    }
    g_app = nullptr;
    aptUnhook(&apt_cookie);
    app_owner.reset();  // saves and closes the collection
    sounds_stop();  // before a jump to the new version, too

    // An update was installed: start the new version once everything has
    // closed. libctru jumps in aptExit, after the services are shut down;
    // jumping from here, with them still open, left a black screen.
    if (g_restart_after_exit) aptSetChainloaderToSelf();

    pf.net_down();
    acExit();
    psExit();
    sounds_stop();
    romfsExit();
#ifdef CLAMSHELL_ANKI
    if (!g_pending_3dsx.empty()) swap_in_3dsx(g_pending_3dsx);
#endif
    gfxExit();
    return 0;
}
#endif
