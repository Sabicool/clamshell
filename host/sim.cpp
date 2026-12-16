#include <chrono>
#include <thread>
// Desktop simulator for the 3DS app: runs the real App with scripted input and
// writes screenshots laid out like the console (top screen above bottom).
//
//   anki3ds-sim <data dir> <script file> <screenshot dir>
//
// Script lines:  key A | key DOWN | hold DOWN 10 | touch 160 120 | type some text |
//                shot name | snap name (mid-animation) | frames 5   (blank lines and # comments ignored)
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <sstream>
#include <string>

#include "app.h"

using namespace anki;

class SimPlatform : public Platform {
public:
    std::string dir, fonts;
    std::deque<std::string> typed;
    std::string data_dir() override { return dir; }
    std::string fonts_dir() override { return fonts; }
    bool keyboard(const std::string& hint, const std::string&, bool password, std::string& out) override {
        if (typed.empty()) {
            fprintf(stderr, "[sim] keyboard '%s' cancelled (no scripted text)\n", hint.c_str());
            return false;
        }
        out = typed.front();
        typed.pop_front();
        fprintf(stderr, "[sim] keyboard '%s' -> %s\n", hint.c_str(), password ? "****" : out.c_str());
        return true;
    }
    // SIM_BUSY_SHOTS=<dir>: every 20th "please wait" frame as a picture, to see progress bars
    int presents = 0;
    void present(const Canvas& top, const Canvas& bottom) override {
        const char* dir = getenv("SIM_BUSY_SHOTS");
        if (!dir || presents++ % 20) return;
        Canvas out(400, 490, rgba(40, 40, 46));
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < 400; x++) out.data()[(size_t)y * 400 + x] = top.data()[(size_t)y * 400 + x];
        for (int y = 0; y < 240; y++)
            for (int x = 0; x < 320; x++) out.data()[(size_t)(y + 250) * 400 + x + 40] = bottom.data()[(size_t)y * 320 + x];
        out.save_png(std::string(dir) + "/busy-" + std::to_string(presents) + ".png");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    int64_t local_clock_ms() override {
        time_t t = time(nullptr);
        struct tm lt;
        localtime_r(&t, &lt);
        // to the millisecond, for animations
        int64_t ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count() % 1000;
        return (int64_t)t * 1000 + ms + (int64_t)lt.tm_gmtoff * 1000;
    }
    std::optional<int32_t> system_minutes_west() override {
        time_t t = time(nullptr);
        struct tm lt;
        localtime_r(&t, &lt);
        return (int32_t)(-lt.tm_gmtoff / 60);
    }
    bool net_up(std::string&) override { return true; }
    void net_down() override {}
};

static void save_shot(App& app, const std::string& path) {
    Canvas out(400, 490, rgba(40, 40, 46));
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 400; x++) out.data()[(size_t)y * 400 + x] = app.top.data()[(size_t)y * 400 + x];
    for (int y = 0; y < 240; y++)
        for (int x = 0; x < 320; x++) out.data()[(size_t)(y + 250) * 400 + x + 40] = app.bottom.data()[(size_t)y * 320 + x];
    out.save_png(path);
}

#include <csignal>
#include <execinfo.h>
#include <unistd.h>
static void on_crash(int sig) {
    void* frames[64];
    int n = backtrace(frames, 64);
    fprintf(stderr, "crashed with signal %d\n", sig);
    backtrace_symbols_fd(frames, n, 2);
    _exit(128 + sig);
}

int main(int argc, char** argv) {
    signal(SIGSEGV, on_crash);
    signal(SIGBUS, on_crash);
    signal(SIGABRT, on_crash);
    if (argc < 4) {
        fprintf(stderr, "usage: anki3ds-sim <data dir> <script> <shot dir>\n");
        return 2;
    }
    SimPlatform pf;
    pf.dir = argv[1];
    std::string exe = argv[0];
    pf.fonts = exe.substr(0, exe.rfind("/build/")) + "/3ds/romfs/fonts";
    App app(pf);
    app.init();
    Input idle;
    app.frame(idle);
    static const std::map<std::string, uint32_t> keys = {
        {"A", K_A},     {"B", K_B},         {"X", K_X},         {"Y", K_Y},          {"L", K_L},
        {"R", K_R},     {"UP", K_UP},       {"DOWN", K_DOWN},   {"LEFT", K_LEFT},    {"RIGHT", K_RIGHT},
        {"START", K_START}, {"SELECT", K_SELECT}, {"ZL", K_ZL}, {"ZR", K_ZR},
        {"PAD_UP", K_PAD_UP}, {"PAD_DOWN", K_PAD_DOWN}, {"PAD_LEFT", K_PAD_LEFT}, {"PAD_RIGHT", K_PAD_RIGHT}};
    std::ifstream script(argv[2]);
    std::string line;
    while (std::getline(script, line)) {
        if (line.empty() || line[0] == '#') continue;
        // let background work (a card being prepared, an answer saving) finish
        // first, as someone reading would
        for (int i = 0; i < 2000 && app.busy(); i++) {
            app.frame(idle);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        std::istringstream ss(line);
        std::string cmd;
        ss >> cmd;
        if (cmd == "key") {
            std::string k;
            ss >> k;
            Input in;
            in.down = in.held = keys.count(k) ? keys.at(k) : 0;
            if (!app.frame(in)) break;
            app.frame(idle);
        } else if (cmd == "hold") {
            // hold <key> <frames> [stick x] [stick y]: press, hold (circle pad there), let go
            std::string k;
            int n = 1, sx = 0, sy = 0;
            ss >> k >> n >> sx >> sy;
            for (int i = 0; i < n; i++) {
                Input in;
                in.held = keys.count(k) ? keys.at(k) : 0;
                if (i == 0) in.down = in.held;
                in.stick_x = sx;
                in.stick_y = sy;
                app.frame(in);
            }
            app.frame(Input{});  // let go
        } else if (cmd == "touch") {
            Input in;
            ss >> in.tx >> in.ty;
            in.touch_down = in.touching = true;
            app.frame(in);
            app.frame(idle);
        } else if (cmd == "drag") {
            // drag x1 y1 x2 y2 [frames]: a stylus stroke
            int x1, y1, x2, y2, n = 20;
            ss >> x1 >> y1 >> x2 >> y2;
            if (!(ss >> n)) n = 20;
            for (int i = 0; i <= n; i++) {
                Input in;
                in.touching = true;
                in.touch_down = i == 0;
                in.tx = x1 + (x2 - x1) * i / n;
                in.ty = y1 + (y2 - y1) * i / n;
                app.frame(in);
            }
            app.frame(idle);
        } else if (cmd == "lid") {
            // lid close | lid open: what the 3DS reports for sleep and wake
            std::string state;
            ss >> state;
            if (state == "close") app.on_pause();
            else app.on_resume();
        } else if (cmd == "type") {
            std::string rest;
            std::getline(ss, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            pf.typed.push_back(rest);
        } else if (cmd == "select") {
            std::string rest;
            std::getline(ss, rest);
            if (!rest.empty() && rest[0] == ' ') rest.erase(0, 1);
            if (!app.debug_select(rest)) fprintf(stderr, "[sim] no deck matching %s\n", rest.c_str());
            app.frame(idle);
        } else if (cmd == "frames") {
            int n = 1;
            ss >> n;
            for (int i = 0; i < n; i++) {  // at the console's pace, so background work moves on
                app.frame(idle);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
        } else if (cmd == "shot") {
            std::string name;
            ss >> name;
            // let animations finish (screen transitions, confetti) so shots are steady
            for (int i = 0; i < 240 && app.animating(); i++) {
                app.frame(idle);
                std::this_thread::sleep_for(std::chrono::milliseconds(16));
            }
            app.dirty = true;
            app.frame(idle);
            save_shot(app, std::string(argv[3]) + "/" + name + ".png");
            fprintf(stderr, "[sim] shot %s\n", name.c_str());
        } else if (cmd == "shot3d") {
            // shot3d <name> <depth 0..1>: each eye's top screen side by side, and as a red-cyan anaglyph
            std::string name;
            float depth = 1;
            ss >> name >> depth;
            app.set_stereo_depth(depth);
            app.dirty = true;
            app.frame(idle);
            Canvas l, r;
            if (!app.stereo(depth, l, r)) l = r = app.top;
            Canvas sbs, ana;
            sbs.resize(l.width() * 2 + 8, l.height(), 0xFF808080);
            ana.resize(l.width(), l.height());
            for (int y = 0; y < l.height(); y++)
                for (int x = 0; x < l.width(); x++) {
                    sbs.data()[(size_t)y * sbs.width() + x] = l.get(x, y);
                    sbs.data()[(size_t)y * sbs.width() + l.width() + 8 + x] = r.get(x, y);
                    ana.data()[(size_t)y * l.width() + x] = 0xFF000000u | (l.get(x, y) & 0xFF0000) | (r.get(x, y) & 0xFFFF);
                }
            sbs.save_png(std::string(argv[3]) + "/" + name + "-sbs.png");
            ana.save_png(std::string(argv[3]) + "/" + name + "-anaglyph.png");
            fprintf(stderr, "[sim] shot3d %s\n", name.c_str());
        } else if (cmd == "snap") {
            // snap <name>: the screens as they are, mid-animation included
            std::string name;
            ss >> name;
            save_shot(app, std::string(argv[3]) + "/" + name + ".png");
            fprintf(stderr, "[sim] snap %s\n", name.c_str());
        } else if (cmd == "holdshot") {
            // holdshot <key> <frames> <stick x> <stick y> <name>: a screenshot while still holding, then let go
            std::string k, name;
            int n = 1, sx = 0, sy = 0;
            ss >> k >> n >> sx >> sy >> name;
            Input in;
            in.held = keys.count(k) ? keys.at(k) : 0;
            in.stick_x = sx;
            in.stick_y = sy;
            for (int i = 0; i < n; i++) {
                in.down = i == 0 ? in.held : 0;
                app.frame(in);
            }
            save_shot(app, std::string(argv[3]) + "/" + name + ".png");
            fprintf(stderr, "[sim] shot %s\n", name.c_str());
            app.frame(Input{});
        }
    }
    return 0;
}
