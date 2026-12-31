#include "errors.h"
#include "app.h"

#include <mutex>
#include "../core/version.h"

#include <sys/stat.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <set>

#include "media.h"
#include "nlohmann/json.hpp"
#include "sync.h"

using json = nlohmann::json;

namespace anki {

using namespace ui;

// The deck list's "Quit Clamshell?" (START)
static const Rect QUIT_BTN = {20, 96, 280, 50}, STAY_BTN = {20, 160, 280, 40};

// ---------------------------------------------------------------- settings

void Settings::load(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return;
    std::string s;
    char buf[1024];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) s.append(buf, n);
    fclose(f);
    json j = json::parse(s, nullptr, false);
    if (!j.is_object()) return;
    endpoint = j.value("endpoint", endpoint);
    hkey = j.value("hkey", hkey);
    username = j.value("username", username);
    if (j.contains("minutes_west") && j["minutes_west"].is_number()) minutes_west = j["minutes_west"].get<int32_t>();
    text_zoom = j.value("text_zoom", text_zoom);
    night = j.value("night", night);
    auto_media = j.value("auto_media", auto_media);
    reveal_hidden = j.value("reveal_hidden", reveal_hidden);
    tz_auto = j.value("tz_auto", tz_auto);
    run_scripts = j.value("run_scripts", run_scripts);
    scratchpad = j.value("scratchpad", scratchpad);
    auto_sync = std::clamp(j.value("auto_sync", auto_sync), 0, 3);
    ring_button = j.value("ring_button", ring_button);
    animations = j.value("animations", animations);
    sounds = j.value("sounds", sounds);
    theme = j.value("theme", theme);
    if (theme == "christmas-2026") theme = "christmas";  // a 0.9.0 test build's name
    southern = j.value("southern", southern);
    colour = j.value("colour", colour);
    check_updates = j.value("check_updates", check_updates);
    update_checked_day = j.value("update_checked_day", update_checked_day);
    if (j.contains("buttons") && j["buttons"].is_object())
        for (auto& [k, v] : j["buttons"].items())
            if (v.is_string()) buttons[k] = v.get<std::string>();
    if (j.contains("note_type_buttons") && j["note_type_buttons"].is_object())
        for (auto& [mid, m] : j["note_type_buttons"].items())
            if (m.is_object())
                for (auto& [k, v] : m.items())
                    if (v.is_string()) nt_buttons[mid][k] = v.get<std::string>();
}

void Settings::save(const std::string& path) const {
    json j = {{"endpoint", endpoint}, {"hkey", hkey},       {"username", username},
              {"text_zoom", text_zoom}, {"night", night}, {"auto_media", auto_media},
              {"reveal_hidden", reveal_hidden}, {"tz_auto", tz_auto}, {"run_scripts", run_scripts},
              {"scratchpad", scratchpad}, {"auto_sync", auto_sync}, {"ring_button", ring_button},
              {"check_updates", check_updates}, {"update_checked_day", update_checked_day},
              {"animations", animations}, {"sounds", sounds}, {"theme", theme}, {"southern", southern}, {"colour", colour}};
    if (minutes_west) j["minutes_west"] = *minutes_west;
    j["buttons"] = buttons;
    j["note_type_buttons"] = nt_buttons;
    FILE* f = fopen(path.c_str(), "wb");
    if (!f) return;
    std::string s = j.dump(2);
    fwrite(s.data(), 1, s.size(), f);
    fclose(f);
}

static bool exists(const std::string& p) {
    struct stat st;
    return stat(p.c_str(), &st) == 0;
}

static std::string fmt_offset(int32_t minutes_west) {
    int east = -minutes_west;
    char buf[32];
    snprintf(buf, sizeof buf, "UTC%c%02d:%02d", east >= 0 ? '+' : '-', std::abs(east) / 60, std::abs(east) % 60);
    return buf;
}

// ---------------------------------------------------------------- lifecycle

// How long each step of studying takes, in timing.txt in the data folder:
// written at once by self-test builds, otherwise kept in memory and written
// a few kilobytes at a time (and when leaving a deck), to keep SD writes rare.
static int64_t step_t_ = 0;
static std::string timing_buf_;
static void flush_timing(const std::string& dir) {
    if (timing_buf_.empty()) return;
    std::string path = dir + "/timing.txt";
    FILE* f = fopen(path.c_str(), "ab");
    if (f && ftell(f) > 256 * 1024) {
        fclose(f);
        f = fopen(path.c_str(), "wb");
    }
    if (f) {
        fwrite(timing_buf_.data(), 1, timing_buf_.size(), f);
        fclose(f);
    }
    timing_buf_.clear();
}
#define STEP_MARK() (step_t_ = pf_.local_clock_ms())
#define STEP_NOTE(text)                                                         \
    do {                                                                        \
        timing_buf_ += "    ";                                                  \
        timing_buf_ += (text);                                                  \
        timing_buf_ += "\n";                                                    \
    } while (0)
#ifdef ANKI3DS_SELFTEST
#define TIMING_FLUSH_AT 0
#else
#define TIMING_FLUSH_AT (64 * 1024)  // normally written from the worker: see App::frame
#endif
#define STEP_TIME(label)                                                          \
    do {                                                                          \
        int64_t now_ = pf_.local_clock_ms();                                      \
        char line_[96];                                                           \
        snprintf(line_, sizeof line_, "%s %lld ms\n", label, (long long)(now_ - step_t_)); \
        timing_buf_ += line_;                                                     \
        if (timing_buf_.size() > TIMING_FLUSH_AT) flush_timing(pf_.data_dir());   \
        step_t_ = pf_.local_clock_ms();                                           \
    } while (0)

static void bg_note(const char* line);
static Worker* g_files_worker = nullptr;
static void write_cached_image(const std::string& path, std::shared_ptr<const Image> img) {
    auto job = [path, img] { write_cache_file(*img, path); };
    if (g_files_worker) g_files_worker->submit(job);
    else job();
}
App::App(Platform& p) : pf_(p) {
    g_slow_image_log = bg_note;
    g_files_worker = &files_;
    g_image_cache_write = write_cached_image;
}
App::~App() {
    finish_job();
    worker_.wait();
    prep_.wait();
    files_.wait();
    g_files_worker = nullptr;
    flush_timing(pf_.data_dir());
}

void App::flush_logs() { flush_timing(pf_.data_dir()); }

void App::note(const std::string& line) { timing_buf_ += line + "\n"; }

// lines from other threads (slow images), moved into the timing log each frame
static std::mutex g_bg_notes_lock;
static std::string g_bg_notes;
static void bg_note(const char* line) {
    std::lock_guard<std::mutex> l(g_bg_notes_lock);
    g_bg_notes += "    ";
    g_bg_notes += line;
    g_bg_notes += "\n";
}

// A couple of kilobytes of timings at a time, written by the worker so the
// SD card write never holds up the screen.
void App::write_logs_in_background() {
    {
        std::lock_guard<std::mutex> l(g_bg_notes_lock);
        if (!g_bg_notes.empty()) {
            timing_buf_ += g_bg_notes;
            g_bg_notes.clear();
        }
    }
    if (timing_buf_.size() < 2048 || job_pending_) return;
    std::string data;
    data.swap(timing_buf_);
    std::string path = pf_.data_dir() + "/timing.txt";
    worker_.submit([path, data] {
        if (FILE* f = fopen(path.c_str(), "ab")) {
            fwrite(data.data(), 1, data.size(), f);
            fclose(f);
        }
    });
}

void App::init() {
    std::string dir = pf_.data_dir();
    // create every missing parent (sdmc:/3ds may not exist on a fresh card)
    for (size_t i = dir.find('/', dir.find(':') + 2); i != std::string::npos; i = dir.find('/', i + 1))
        mkdir(dir.substr(0, i).c_str(), 0755);
    mkdir(dir.c_str(), 0755);
    col_path_ = dir + "/collection.anki2";
    media_dir_ = dir + "/collection.media";
    // screen-sized copies of slow images, made as they're first shown
    g_image_cache_dir = pf_.data_dir() + "/image-cache";
    mkdir(g_image_cache_dir.c_str(), 0777);
#ifdef ANKI3DS_SELFTEST
    g_image_cache_min_ms = 0;  // the emulator is too quick to be slow: keep every image, to test the cache
#endif
    settings_path_ = dir + "/settings.json";
    mkdir(media_dir_.c_str(), 0755);
    settings_.load(settings_path_);
    if (settings_.sounds) sounds_ready_ = pf_.start_sounds();
    std::string err;
    if (!fonts_.load(pf_.fonts_dir(), err)) {
        // Nothing can be drawn without fonts; keep going so the platform can show a console error.
    }
    view_ = std::make_unique<CardView>(fonts_);
    engine_ = make_anki_engine();  // Anki's own backend when built with it
    if (!engine_) engine_ = make_cpp_engine();
    if (exists(col_path_)) open_collection();
    else mode_ = Mode::Setup;
    startup_sync_due_ = eng()->is_open() && mode_ == Mode::Decks && (settings_.auto_sync & 1);
    startup_update_due_ = eng()->is_open() && mode_ == Mode::Decks;
    dirty = true;
}

void App::on_pause() {
    if (!paused_at_ms_) paused_at_ms_ = pf_.local_clock_ms();
    flush_timing(pf_.data_dir());
    // the lid may stay closed until the battery runs out: get the answers so
    // far into the collection file (queued behind any answer still saving)
    if (engine_ && engine_->is_open()) {
        Engine* e = engine_.get();
        worker_.submit([e] { e->checkpoint(); });
    }
}

void App::on_resume() {
    if (!paused_at_ms_) return;
    if (mode_ == Mode::Review) shown_at_ms_ += pf_.local_clock_ms() - paused_at_ms_;
    paused_at_ms_ = 0;
}

int64_t App::utc_ms() {
    int32_t west = settings_.minutes_west.value_or(0);
    return pf_.local_clock_ms() + (int64_t)west * 60000;
}

void App::configure_clock() {
    eng()->set_clock([this] { return utc_ms(); }, settings_.minutes_west.value_or(0));
}

void App::open_collection() {
    std::string err;
    if (!eng()->open(col_path_, err)) {
        show_message("Couldn't open your collection", err + "\n\nYou can download it again from your sync server in Settings.",
                     Mode::Settings);
        return;
    }
    if (!settings_.minutes_west || settings_.tz_auto) {
        // Use the host's time zone if it has one (desktop simulator), otherwise the
        // offset desktop Anki last recorded in the collection.
        auto sys = pf_.system_minutes_west();
        int32_t west = sys ? *sys : eng()->recorded_minutes_west().value_or(settings_.minutes_west.value_or(0));
        if (settings_.minutes_west != west) {
            settings_.minutes_west = west;
            settings_.save(settings_path_);
        }
    }
    configure_clock();
    build_rows();
    mode_ = Mode::Decks;
}

// ---------------------------------------------------------------- deck rows

void App::build_rows() {
    refresh_sync_state();
    rows_.clear();
    if (!eng()->is_open()) return;
    std::vector<std::string> collapsed_names;  // children of these are hidden
    for (const DeckEntry& d : eng()->decks()) {
        bool hidden = false;
        for (auto& cn : collapsed_names)
            if (d.full_name.size() > cn.size() + 2 && d.full_name.compare(0, cn.size(), cn) == 0 &&
                d.full_name.compare(cn.size(), 2, "::") == 0)
                hidden = true;
        bool collapsed = d.collapsed;
        if (std::find(collapsed_local_.begin(), collapsed_local_.end(), d.id) != collapsed_local_.end())
            collapsed = !collapsed;
        if (collapsed && d.has_children && !hidden) collapsed_names.push_back(d.full_name);
        if (hidden) continue;
        rows_.push_back({d.id, d.name, d.full_name, d.depth, d.has_children, collapsed && d.has_children, d.counts,
                         d.filtered});
    }
    if (sel_ >= (int)rows_.size()) sel_ = std::max(0, (int)rows_.size() - 1);
}

bool App::debug_select(const std::string& needle) {
    for (size_t i = 0; i < rows_.size(); i++) {
        if (rows_[i].full_name.find(needle) != std::string::npos) {
            sel_ = (int)i;
            list_scroll_ = std::max(0, sel_ - 4);
            dirty = true;
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------- frame

bool App::frame(const Input& raw) {
    // The menus take the circle pad and C-stick as the D-pad; studying uses them
    // to scroll the card and for the rating ring, so drops the arrow presses.
    Input in = raw;
    const uint32_t PAD = K_PAD_UP | K_PAD_DOWN | K_PAD_LEFT | K_PAD_RIGHT;
    for (uint32_t* k : {&in.down, &in.held}) {
        uint32_t p = mode_ == Mode::Review ? 0 : *k;
        *k = (*k & ~PAD) | ((p & K_PAD_UP) ? K_UP : 0) | ((p & K_PAD_DOWN) ? K_DOWN : 0) |
             ((p & K_PAD_LEFT) ? K_LEFT : 0) | ((p & K_PAD_RIGHT) ? K_RIGHT : 0);
    }
    if (quit_) return false;  // closing to start an installed update
    const Mode before = mode_;
    sfx_played_ = false;
    if (in.down || in.touch_down) press_mode_ = mode_;
    update_press(in);
    if (animating_) dirty = true;
    if (in.down || in.touch_down || in.scroll || in.scroll_x) dirty = true;
    if (flash_rating_ && mode_ != Mode::Review) flash_rating_ = 0;  // left mid-fade: don't redraw forever
    if (flash_rating_) dirty = true;  // fading out (draw_rating_flash ends it)
    if (startup_sync_due_ && mode_ == Mode::Decks) {
        startup_sync_due_ = false;
        sync_flow(true);
    }
    if (update_retry_ms_ && mode_ == Mode::Decks && pf_.local_clock_ms() >= update_retry_ms_) {
        update_retry_ms_ = 0;
        startup_update_due_ = true;
    }
    if (startup_update_due_ && !startup_sync_due_ && mode_ == Mode::Decks) {
        startup_update_due_ = false;
        update_flow(true);
    }
    // the answer saved in the background: show what the backend says
    if (job_pending_ && job_done_) {
        job_pending_ = false;
        apply_job();
    }
    // things waiting on the background threads, done as soon as they can be
    if (mode_ == Mode::Review) {
        if (loading_card_) {
            collect_prefetch();
            if (prefetch_ && card_ && prefetch_->card_id == card_->id) {
                present_card("");
            } else if (!prefetch_job_) {  // its preparation failed
                force_present_ = true;
                present_card("");
            }
        }
        if (pending_reveal_ && (!ahead_ || ahead_->done)) show_answer();
        if (pending_rating_ >= 0) {
            bool saving = job_pending_ && !job_done_;
            bool preparing = !prefetch_ && prefetch_job_ && next_id_ && prefetch_job_->card_id == next_id_ &&
                             !prefetch_job_->done;
            if (!saving && !preparing) {
                int r = pending_rating_;
                pending_rating_ = -1;
                if (card_ && card_->id == pending_card_ && answer_shown_) answer_now((Rating)r, pending_millis_);
                dirty = true;
            }
        }
    }
    // the next card, prepared in the background, as soon as it's ready
    write_logs_in_background();
    if (mode_ == Mode::Review) {
        collect_prefetch();
        if (prefetch_due_ && !job_pending_) start_prefetch();
    }
    switch (mode_) {
        case Mode::Setup: on_setup(in); break;
        case Mode::Decks:
            // START asks first: it's easy to press by accident
            if (confirm_quit_) {
                if ((in.down & (K_A | K_START)) || (in.touch_down && hit(QUIT_BTN, in.tx, in.ty))) return false;
                if ((in.down & K_B) || (in.touch_down && hit(STAY_BTN, in.tx, in.ty))) {
                    confirm_quit_ = false;
                    dirty = true;
                }
                break;
            }
            if (in.down & K_START) {
                confirm_quit_ = true;
                dirty = true;
                break;
            }
            on_decks(in);
            break;
        case Mode::Review: on_review(in); break;
        case Mode::Done:
            if ((in.down & K_SELECT) && can_undo_) {
                undo();
                break;
            }
            if ((in.down & K_Y) || (in.touch_down && hit({20, 150, 280, 40}, in.tx, in.ty))) {
                open_deck_menu(deck_id_, Mode::Done);  // e.g. study ahead
                break;
            }
            if (in.down & (K_A | K_B | K_START) || in.touch_down) {
                build_rows();
                mode_ = Mode::Decks;
                sync_after_studying();
            }
            break;
        case Mode::Settings: on_settings(in); break;
        case Mode::Buttons: on_buttons(in); break;
        case Mode::DeckMenu: on_deck_menu(in); break;
        case Mode::Optimise: on_optimise(in); break;
        case Mode::Update: on_update(in); break;
        case Mode::Message:
            // About has a second button: look for an update now
            if (message_title_.compare(0, 6, "About ") == 0 &&
                ((in.down & K_Y) || (in.touch_down && hit({20, 142, 280, 36}, in.tx, in.ty)))) {
                update_flow(false);
                break;
            }
            if (in.down & (K_A | K_B) || in.touch_down) {
                mode_ = message_return_;
                if (mode_ == Mode::Decks) build_rows();
            }
            break;
        case Mode::ConfirmDownload:
            if (in.down & K_A) full_download_flow();
            else if (in.down & K_B) mode_ = download_requested_ ? Mode::Settings : Mode::Decks;
            break;
    }
    // the menus' sounds (studying has its own, in show_answer and answer)
    if (before != Mode::Review && !sfx_played_) {
        if (mode_ != before && mode_ != Mode::Review && (in.down & K_B)) sfx(Sfx::Back);
        else if (mode_ != before) sfx(Sfx::Select);
        else if (in.down & (K_UP | K_DOWN | K_L | K_R)) sfx(Sfx::Move);
        else if (in.down & (K_LEFT | K_RIGHT | K_A)) sfx(Sfx::Toggle);
    }
    if (dirty) draw();
    else if (trans_old_top_) compose_transition();
    else if (fx_base_ && fx_mode() && fx_.step(pf_.local_clock_ms())) {
        fx_.draw(top, *fx_base_, theme(settings_.night).bg);
        draws++;
    }
    return true;
}

// ---------------------------------------------------------------- animations and sounds

void App::sfx(Sfx s) {
    sfx_played_ = true;
    if (settings_.sounds && sounds_ready_) pf_.play(s);
}

// Eases g towards target (in pixels) over about a tenth of a second; further
// than `jump` away (a wrap from the last row to the first), it goes straight there.
float App::glide(Glide& g, float target, float jump) {
    int64_t now = pf_.local_clock_ms();
    if (!settings_.animations || std::fabs(target - g.y) > jump) {
        g.y = target;
        g.ms = now;
        return target;
    }
    // at rest until now: start from one frame's step, however long it rested
    float dt = g.y == target ? 0.0f : (float)std::clamp<int64_t>(now - g.ms, 0, 50);
    g.ms = now;
    g.y += (target - g.y) * (1 - std::exp(-dt / 35.0f));
    if (std::fabs(target - g.y) < 0.6f) g.y = target;
    else animating_ = true;
    return g.y;
}

// Buttons sink while the stylus or their key holds them down. Only the
// pressed button is redrawn, and only when that changes.
void App::update_press(const Input& in) {
    ui::Press p;
    // not under the ring, the touch menu or the magnifier, which cover the buttons
    p.on = settings_.animations && press_mode_ == mode_ &&
           !(mode_ == Mode::Review && (ring_open_ || ring_pending_ || menu_open_ || zoom_open_));
    p.touching = in.touching;
    p.tx = in.tx;
    p.ty = in.ty;
    static const std::pair<uint32_t, const char*> names[] = {
        {K_A, "A"}, {K_B, "B"}, {K_X, "X"}, {K_Y, "Y"}, {K_L, "L"}, {K_R, "R"},
        {K_ZL, "ZL"}, {K_ZR, "ZR"}, {K_SELECT, "SEL"}, {K_START, "START"}};
    for (auto& [k, n] : names)
        if (in.held & k) p.hints.push_back(n);
    ui::set_press(p);
    ui::Button began;
    if (ui::update_pressed(bottom, fonts_, &began)) {
        draws++;
        if (!began.label.empty() && mode_ != Mode::Review && in.touch_down)
            sfx(began.hint == "B" || began.label == "Back" || began.label == "Not now" ? Sfx::Back : Sfx::Select);
    }
}

static bool has_transitions(Mode m) { return m != Mode::Review; }
static int depth(Mode m) {
    switch (m) {
        case Mode::Decks: case Mode::Setup: return 0;
        case Mode::Buttons: case Mode::Optimise: return 2;
        default: return 1;
    }
}

// A dip between screens: the old ones fade to the background, then the new
// ones fade in while sliding a little from the side they lie in (deeper
// screens from the right), over TRANS_MS. Text never overlaps text.
static const int TRANS_MS = 240;
static const float TRANS_OUT = 0.35f;  // the part of it spent fading out

// out = from * (256 - a) + to * a, with `to` read `shift` pixels to the left
// (to == nullptr: the colour `bg`)
static void blend_rows(uint32_t* out, const uint32_t* from_px, const uint32_t* to_px, uint32_t bg, int w, int h,
                       int shift, uint32_t a) {
    for (int y = 0; y < h; y++) {
        const uint32_t* o = from_px ? from_px + (size_t)y * w : nullptr;
        const uint32_t* n = to_px ? to_px + (size_t)y * w : nullptr;
        uint32_t* d = out + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            int sx = std::clamp(x - shift, 0, w - 1);
            uint32_t p = o ? o[x] : bg, q = n ? n[sx] : bg;
            uint32_t rb = (((p & 0xFF00FF) * (256 - a) + (q & 0xFF00FF) * a) >> 8) & 0xFF00FF;
            uint32_t g = (((p & 0xFF00) * (256 - a) + (q & 0xFF00) * a) >> 8) & 0xFF00;
            d[x] = 0xFF000000u | rb | g;
        }
    }
}

void App::compose_transition() {
    float k = (pf_.local_clock_ms() - trans_ms_) / (float)TRANS_MS;
    if (k >= 1 || k < 0) {
        top = *trans_new_top_;
        bottom = *trans_new_bottom_;
        fx_.forget_patches();  // the new screen as drawn, without particles
        end_transition();
        // how smooth it was on this console (TRANS_MS at 60 fps would be ~14 frames)
        note("transition: " + std::to_string(trans_frames_) + " frames");
        draws++;
        return;
    }
    trans_frames_++;
    uint32_t bg = theme(settings_.night).bg;
    if (k < TRANS_OUT) {
        float f = k / TRANS_OUT;
        uint32_t a = (uint32_t)std::lround(f * f * 256);  // ease in
        blend_rows(top.data(), trans_old_top_->data(), nullptr, bg, 400, 240, 0, a);
        blend_rows(bottom.data(), trans_old_bottom_->data(), nullptr, bg, 320, 240, 0, a);
    } else {
        float f = (k - TRANS_OUT) / (1 - TRANS_OUT);
        float e = 1 - (1 - f) * (1 - f) * (1 - f);  // ease out
        uint32_t a = (uint32_t)std::lround(e * 256);
        int shift = (int)std::lround(trans_dir_ * 14 * (1 - e));
        blend_rows(top.data(), nullptr, trans_new_top_->data(), bg, 400, 240, shift, a);
        blend_rows(bottom.data(), nullptr, trans_new_bottom_->data(), bg, 320, 240, shift, a);
    }
    draws++;
}

void App::end_transition() {
    trans_old_top_.reset();
    trans_old_bottom_.reset();
    trans_new_top_.reset();
    trans_new_bottom_.reset();
}

// A sync/network error: the plain version on screen, the original in log.txt
void App::show_error(const std::string& title, const std::string& raw, Mode ret) {
    std::string plain = plain_error(raw, settings_.endpoint);
    if (plain != raw) log_line(title + " (details)", raw);
    sfx(Sfx::Error);
    show_message(title, plain, ret);
}

void App::log_line(const std::string& title, const std::string& body) {
    if (FILE* f = fopen((pf_.data_dir() + "/log.txt").c_str(), "ab")) {
        time_t now = (time_t)(pf_.local_clock_ms() / 1000);
        char ts[32];
        struct tm tmv;
        gmtime_r(&now, &tmv);
        strftime(ts, sizeof ts, "%Y-%m-%d %H:%M", &tmv);
        fprintf(f, "[%s] %s: %s\n", ts, title.c_str(), body.c_str());
        fclose(f);
    }
}

void App::show_message(const std::string& title, const std::string& body, Mode ret) {
    // Kept on the SD card so problems can be reported; not About, which names the account
    if (title.compare(0, 6, "About ") != 0) log_line(title, body);
    message_title_ = title;
    message_body_ = body;
    message_return_ = ret;
    mode_ = Mode::Message;
    dirty = true;
}

// The "please wait" screens. frac: how far along (0..1), -1 for a bar that
// slides back and forth (it isn't known how much is left), or -2 for no bar.
void App::progress(const std::string& title, const std::string& detail, float frac) {
    end_transition();
    fx_base_.reset();  // this screen has no particles
    ui::begin_buttons();  // none on this screen to press
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    bottom.resize(320, 240, t.bg);
    text_centered(top, fonts_, {0, 70, 400, 30}, title, 20, t.text, FACE_SANS_BOLD);
    auto lines = wrap(fonts_, detail, 15, 360);
    float y = 112;
    for (auto& l : lines) {
        text_centered(top, fonts_, {0, (int)y, 400, 20}, l, 15, t.dim);
        y += 20;
    }
    text_centered(bottom, fonts_, {0, 100, 320, 30}, "Please wait…", 16, t.dim);
    if (frac >= -1) {
        const int bx = 70, by = std::max(170, (int)y + 14), bw = 260, bh = 12;
        top.fill_round_rect(bx, by + 1, bw, bh, 6, rgba(0, 0, 0, settings_.night ? 60 : 25));
        top.fill_round_rect(bx, by, bw, bh, 6, t.border);
        int x0, w;
        if (frac >= 0) {
            x0 = bx;
            w = std::max(bh, (int)std::lround(bw * std::min(1.0f, frac)));
        } else {
            // a third of the bar gliding from end to end and back
            float k = (pf_.local_clock_ms() % 1600) / 800.0f;
            k = k > 1 ? 2 - k : k;
            k = k * k * (3 - 2 * k);
            w = bw / 3;
            x0 = bx + (int)std::lround((bw - w) * k);
        }
        top.fill_round_rect(x0, by, w, bh, 6, t.accent);
        top.fill_round_rect(x0 + 3, by + 2, std::max(0, w - 6), 3, 1, rgba(255, 255, 255, 80));  // gloss
    }
    draws++;
    pf_.present(top, bottom);
}

// Runs job on the collection thread while this one keeps the progress screen
// moving. poll, called each frame, may update the detail line and returns how
// far along it is (0..1) or -1 if that isn't known. The job mustn't call
// progress() or eng(): it's on another thread.
void App::run_busy(const std::string& title, const std::string& detail, const std::function<void()>& job,
                   const std::function<float(std::string&)>& poll) {
    eng();  // anything queued before it finishes first
    std::atomic<bool> done{false};
    worker_.submit([&] {
        job();
        done = true;
    });
    std::string d = detail;
    while (!done) {
        float f = poll ? poll(d) : -1.0f;
        progress(title, d, f);  // waits for the screen's next frame
    }
    worker_.wait();
}

// what a running sync has done so far, for the progress screen
static std::string sync_line(const Engine::NetProgress& p) {
    if (p.stage == "finalizing") return "Finishing";
    if (p.stage == "syncing") {
        if (!p.sent && !p.received) return "Comparing changes";
        return std::to_string(p.sent) + " sent · " + std::to_string(p.received) + " received";
    }
    return "Connecting";
}

// ---------------------------------------------------------------- updates
// Once a day when the app opens (Settings > Check for updates), or on request
// from About or Settings: asks GitHub for a newer release (app/updater.h),
// shows its notes, and on A downloads and installs it (Platform::install_update).
// Runs on the main thread like syncing, so it never overlaps a sync.

void App::update_flow(bool automatic) {
    Mode back = mode_ == Mode::Settings ? Mode::Settings : mode_ == Mode::Message ? message_return_ : Mode::Decks;
    std::string asset = pf_.update_asset();
    if (asset.empty()) {
        if (!automatic)
            show_message("Updates", "This copy can't update itself. New versions are at github.com/" CLAMSHELL_REPO
                                    "/releases.", back);
        return;
    }
    int64_t today = pf_.local_clock_ms() / 86400000;
    if (automatic && (!settings_.check_updates || settings_.update_checked_day == today)) return;
    if (!automatic) progress("Checking for updates…", "github.com/" CLAMSHELL_REPO);
    std::string err;
    std::optional<Release> rel;
    bool ok = pf_.net_up(err) && find_update(ANKI3DS_VERSION, asset, rel, err);
    pf_.net_down();
    if (automatic) {
        if (!ok) {
            // quietly. Just after starting, the network may not be ready (a 3DS has
            // failed to connect a second after a sync): try again a minute later,
            // while the deck list is up, and otherwise next time the app opens.
            note("update check failed: " + err);
            if (++update_retries_ <= 3) update_retry_ms_ = pf_.local_clock_ms() + 60000;
            return;
        }
        settings_.update_checked_day = today;
        settings_.save(settings_path_);
        if (!rel) return;
    } else if (!ok) {
        show_error("Couldn't check for updates", err, back);
        return;
    } else if (!rel) {
        show_message("No update", "You have the latest version, " ANKI3DS_VERSION_LABEL ".", back);
        return;
    }
    update_ = rel;
    update_installed_ = false;
    update_status_.clear();
    update_return_ = back;
    update_scroll_ = 0;
    mode_ = Mode::Update;
    dirty = true;
}

void App::install_update_flow() {
    if (!update_) return;
    std::string err, version = update_->version;
    int64_t last = 0;
    bool installing = false;
    auto shown = [&](size_t done, size_t total) {
        if (!total) total = update_->size;
        if (total && done >= total) {
            if (!installing) progress("Installing Clamshell " + version + "…", "Don't turn off the 3DS.");
            installing = true;
            return true;
        }
        int64_t now = pf_.local_clock_ms();
        if (now - last < 250 && done) return true;
        last = now;
        char line[96];
        snprintf(line, sizeof line, "%.1f of %.1f MB. Don't turn off the 3DS.", done / 1048576.0, total / 1048576.0);
        progress("Downloading Clamshell " + version + "…", line, total ? (float)done / total : -2);
        return true;
    };
    // a failed download or write is tried again (twice) before giving up
    bool ok = false;
    for (int attempt = 1; attempt <= 3 && !ok; attempt++) {
        err.clear();
        installing = false;
        last = 0;
        shown(0, update_->size);
        ok = pf_.net_up(err) && pf_.install_update(update_->url, update_->size, shown, err);
        pf_.net_down();
        if (!ok && attempt < 3) log_line("Update to " + version + " failed, trying again", err);
    }
    if (!ok) {
        log_line("Update to " + version + " failed", err);
        update_status_ = plain_error(err, settings_.endpoint);
    } else {
        log_line("Updated", "installed " + version);
        update_installed_ = true;
    }
    dirty = true;
}

void App::on_update(const Input& in) {
    if (!update_) {
        mode_ = Mode::Decks;
        return;
    }
    bool a = (in.down & K_A) || (in.touch_down && hit({20, 90, 280, 50}, in.tx, in.ty));
    bool b = (in.down & K_B) || (in.touch_down && hit({20, 150, 280, 40}, in.tx, in.ty));
    if (update_installed_) {
        // close, and the platform starts the new version (or the user opens it again)
        if (a) {
            restart_requested_ = pf_.restart_after_exit();
            quit_ = true;
        } else if (b) {
            mode_ = update_return_;
            if (mode_ == Mode::Decks) build_rows();
        }
        dirty = true;
        return;
    }
    if (in.down & (K_DOWN | K_UP)) {
        int max_scroll = std::max(0, update_notes_end_ + update_scroll_ - 232);
        update_scroll_ = std::clamp(update_scroll_ + ((in.down & K_DOWN) ? 40 : -40), 0, max_scroll);
        dirty = true;
    }
    if (a) {
        update_status_.clear();
        install_update_flow();
    } else if (b) {
        mode_ = update_return_;
        if (mode_ == Mode::Decks) build_rows();
        dirty = true;
    }
}

void App::draw_update() {
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    bottom.resize(320, 240, t.bg);
    if (!update_) return;
    std::string name = "Clamshell " + update_->version;
    if (update_installed_) {
        bool restarts = pf_.update_asset() == "clamshell.cia";
        text_centered(top, fonts_, {0, 70, 400, 30}, name + " is installed", 20, t.text, FACE_SANS_BOLD);
        paragraph(top, fonts_, 40, 112, 320,
                  restarts ? "Press A to restart Clamshell into the new version."
                           : "Press A to close Clamshell. The new version takes its place as it closes: then open it "
                             "again from the Homebrew Launcher.",
                  15, t.dim);
        button(bottom, fonts_, {{20, 90, 280, 50}, restarts ? "Restart now" : "Close Clamshell", "", "A"},
               settings_.night);
        button(bottom, fonts_, {{20, 150, 280, 40}, "Later", "", "B", t.hard}, settings_.night);
        return;
    }
    std::string notes = update_->notes.empty() ? "No notes for this version." : update_->notes;
    update_notes_end_ = (int)paragraph(top, fonts_, 24, 66 - update_scroll_, 352, notes, 13, t.text);
    top.fill_rect(0, 0, 400, 60, t.bg);
    text_centered(top, fonts_, {0, 12, 400, 26}, name + " is available", 20, t.text, FACE_SANS_BOLD);
    std::string sub = std::string("You have ") + ANKI3DS_VERSION_LABEL + (update_->prerelease ? ". A test release." : ".");
    if (update_notes_end_ > 236 || update_scroll_ > 0) sub += "  ▲ ▼ scroll";
    text_centered(top, fonts_, {0, 38, 400, 18}, sub, 13, t.dim);
    char size[32];
    snprintf(size, sizeof size, "%.1f MB", update_->size / 1048576.0);
    button(bottom, fonts_, {{20, 90, 280, 50}, "Install", size, "A"}, settings_.night);
    button(bottom, fonts_, {{20, 150, 280, 40}, "Later", "", "B", t.hard}, settings_.night);
    if (!update_status_.empty()) paragraph(bottom, fonts_, 20, 14, 280, update_status_, 13, t.again);
    else paragraph(bottom, fonts_, 20, 20, 280, "Your cards and settings stay as they are.", 13, t.dim);
}

// ---------------------------------------------------------------- setup

// Also reached from Settings > Sign in again, where B goes back
void App::on_setup(const Input& in) {
    Button web{{20, 50, 280, 56}, "Sign in to AnkiWeb", "", "A"};
    Button own{{20, 140, 280, 40}, "Use my own sync server", "", "X"};
    if ((in.down & K_A) || (in.touch_down && hit(web.r, in.tx, in.ty))) login_flow(false);
    else if ((in.down & K_X) || (in.touch_down && hit(own.r, in.tx, in.ty))) login_flow(true);
    else if ((in.down & K_B) && eng()->is_open()) {
        mode_ = Mode::Settings;
        dirty = true;
    }
}

void App::draw_setup() {
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    text_centered(top, fonts_, {0, 28, 400, 40}, APP_NAME, 30, t.text, FACE_SANS_BOLD);
    float y = paragraph(top, fonts_, 30, 86, 340,
                        "Sign in to AnkiWeb, or your own Anki sync server, to download your collection. "
                        "Reviews you do here sync back, using exactly the same scheduling as Anki on your "
                        "other devices.",
                        15, t.text);
    paragraph(top, fonts_, 30, y + 8, 340,
              "AnkiWeb sync is used with the Anki team's permission. This 3DS never uploads a whole collection.",
              13, t.dim);
    bottom.resize(320, 240, t.bg);
    button(bottom, fonts_, {{20, 50, 280, 56}, "Sign in to AnkiWeb", "", "A"}, settings_.night);
    text_centered(bottom, fonts_, {20, 108, 280, 20}, "Your AnkiWeb email and password", 12, t.dim);
    button(bottom, fonts_, {{20, 140, 280, 40}, "Use my own sync server", "", "X"}, settings_.night);
    text_centered(bottom, fonts_, {20, 182, 280, 20}, "e.g. http://192.168.1.20:8080/", 12, t.dim);
    text_centered(bottom, fonts_, {0, 214, 320, 20}, eng()->is_open() ? "B Back" : "Press HOME to exit", 12,
                  t.dim);
}

void App::confirm_download(bool requested) {
    unsynced_reviews_ = eng()->is_open() ? eng()->unsynced_reviews() : 0;
    download_requested_ = requested;
    mode_ = Mode::ConfirmDownload;
    dirty = true;
}

void App::login_flow(bool custom_server) {
    std::string endpoint = settings_.endpoint;
    if (custom_server) {
        std::string url;
        if (!pf_.keyboard("Sync server URL (e.g. http://192.168.1.20:8080/)",
                          endpoint == "https://sync.ankiweb.net/" ? "http://" : endpoint, false, url))
            return;
        std::string why;
        if (!normalise_server_url(url, endpoint, why)) {
            show_message("Check the address", why, eng()->is_open() ? Mode::Settings : Mode::Setup);
            return;
        }
    } else {
        endpoint = "https://sync.ankiweb.net/";
    }
    std::string user, pass;
    if (!pf_.keyboard(custom_server ? "Username" : "AnkiWeb email", settings_.username, false, user)) return;
    if (!pf_.keyboard("Password", "", true, pass)) return;
    progress("Signing in…", endpoint);
    std::string err;
    if (!pf_.net_up(err)) {
        show_message("No network", err, mode_ == Mode::Setup ? Mode::Setup : Mode::Settings);
        return;
    }
    std::string key, final_endpoint;
    if (!eng()->login(endpoint, user, pass, key, final_endpoint, err)) {
        pf_.net_down();
        std::string prev = settings_.endpoint;
        settings_.endpoint = endpoint;  // so the message names the server just tried
        show_error("Sign-in failed", err, eng()->is_open() ? Mode::Settings : Mode::Setup);
        settings_.endpoint = prev;
        return;
    }
    settings_.endpoint = final_endpoint;
    settings_.hkey = key;
    settings_.username = user;
    settings_.save(settings_path_);
    if (!eng()->is_open()) {
        pf_.net_down();
        full_download_flow();
    } else {
        pf_.net_down();
        sync_flow();
    }
}

// ---------------------------------------------------------------- sync

// automatic: started by the "Sync automatically" setting. Problems go in the
// deck list's status line rather than a message, except a full download, which always asks.
void App::free_for_network() {
    settle_prep();
    cancel_prefetch();
    ahead_.reset();
    clear_media_image_cache();
}

void App::sync_flow(bool automatic) {
    free_for_network();
    if (settings_.hkey.empty()) {
        if (!automatic) show_message("Not signed in", "Sign in from Settings first.", Mode::Decks);
        return;
    }
    std::string err;
    progress("Syncing…", "Connecting");
    if (!pf_.net_up(err)) {
        if (automatic) {
            status_ = "Couldn't sync: " + err;
            mode_ = Mode::Decks;
            build_rows();
            dirty = true;
        } else {
            show_message("No network", err, Mode::Decks);
        }
        return;
    }
    Engine* e = eng();
    SyncOutcome r;
    std::mutex stage_m;
    std::string stage = "Connecting";  // the C++ engine reports in words instead
    run_busy(
        "Syncing…", stage,
        [&] {
            r = e->sync(settings_.endpoint, settings_.hkey, [&](const std::string& s) {
                std::lock_guard<std::mutex> l(stage_m);
                stage = s;
            });
        },
        [&](std::string& d) {
            Engine::NetProgress p = e->net_progress();
            if (p.kind == "sync") {
                d = sync_line(p);
            } else {
                std::lock_guard<std::mutex> l(stage_m);
                d = stage;
            }
            return -1.0f;
        });
    pf_.net_down();
    if (r.new_endpoint) {
        settings_.endpoint = *r.new_endpoint;
        settings_.save(settings_path_);
    }
    switch (r.kind) {
        case SyncOutcome::NoChanges:
        case SyncOutcome::Synced: {
            if (settings_.tz_auto && !pf_.system_minutes_west()) {
                int32_t west = eng()->recorded_minutes_west().value_or(settings_.minutes_west.value_or(0));
                if (west != settings_.minutes_west) {
                    settings_.minutes_west = west;
                    settings_.save(settings_path_);
                    configure_clock();
                }
            }
            status_.clear();  // the deck screen's sync line says when and what's left
            sfx(Sfx::Synced);
            if (!r.message.empty()) show_message("Message from the sync server", r.message, Mode::Decks);
            else mode_ = Mode::Decks;
            build_rows();
            break;
        }
        case SyncOutcome::FullRequired:
            if (r.download_ok) {
                confirm_download(false);
            } else {
                show_message("Can't sync",
                             "The server's collection is empty. Sync from desktop Anki first.", Mode::Decks);
            }
            break;
        default:
            if (automatic) {
                status_ = "Couldn't sync: " + plain_error(r.error, settings_.endpoint);
                log_line("Sync failed", r.error);
                mode_ = Mode::Decks;
                build_rows();
            } else {
                show_error("Sync failed", r.error, Mode::Decks);
            }
    }
    dirty = true;
}

void App::sync_after_studying() {
    if (reviewed_ > 0 && (settings_.auto_sync & 2)) sync_flow(true);
}

void App::full_download_flow() {
    free_for_network();
    std::string err;
    progress("Downloading collection…", "Connecting");
    if (!pf_.net_up(err)) {
        show_message("No network", err, eng()->is_open() ? Mode::Decks : Mode::Setup);
        return;
    }
    // bytes so far: the C++ engine reports them through on_bytes, Anki's through net_progress
    std::atomic<size_t> got{0}, of{0};
    auto on_bytes = [&](size_t done, size_t total) {
        got = done;
        of = total;
    };
    Engine* e = eng();
    bool ok = false;
    run_busy(
        "Downloading collection…", "Connecting",
        [&] { ok = e->full_download(settings_.endpoint, settings_.hkey, col_path_, on_bytes, err); },
        [&](std::string& d) {
            Engine::NetProgress p = e->net_progress();
            size_t done = p.kind == "full" ? p.done : got.load(), total = p.kind == "full" ? p.total : of.load();
            if (!done && !total) return -1.0f;
            if (total && done >= total) {
                d = "Checking the collection";
                return -1.0f;
            }
            char buf[64];
            if (total) snprintf(buf, sizeof buf, "%.1f of %.1f MB", done / 1048576.0, total / 1048576.0);
            else snprintf(buf, sizeof buf, "%.1f MB", done / 1048576.0);
            d = buf;
            return total ? (float)done / total : -1.0f;
        });
    pf_.net_down();
    if (!ok) {
        show_error("Download failed", err, eng()->is_open() ? Mode::Decks : Mode::Setup);
        return;
    }
    open_collection();
    status_ = "Downloaded from the sync server";
    dirty = true;
}

void App::media_flow(int64_t deck_id, bool quiet) {
    if (settings_.hkey.empty()) return;
    auto names = missing_files(eng()->deck_media_names(deck_id), media_dir_);
    if (names.empty()) {
        if (!quiet) show_message("Images", "All images for this deck are already on the SD card.", Mode::Decks);
        return;
    }
    fetch_media(names, quiet);
}

// quiet: fetching before a study session; never interrupt it with a message
void App::fetch_media(const std::vector<std::string>& names, bool quiet) {
    std::string err;
    progress("Downloading images…", std::to_string(names.size()) + " files", 0);
    if (!pf_.net_up(err)) {
        if (!quiet) show_message("No network", err, Mode::Decks);
        return;
    }
    SyncClient client(settings_.endpoint);
    client.hkey = settings_.hkey;
    MediaDownloadResult res;
    bool ok = download_media(client, names, media_dir_, res, err, [this](int done, int total) {
        progress("Downloading images…", std::to_string(done) + " of " + std::to_string(total),
                 total ? (float)done / total : -2);
    });
    pf_.net_down();
    if (quiet) return;  // study anyway; missing images just don't show
    if (!ok) show_error("Image download stopped", err, Mode::Decks);
    else
        show_message("Images",
                     "Downloaded " + std::to_string(res.downloaded) + " files." +
                         (res.unavailable ? " " + std::to_string(res.unavailable) + " are missing on the server." : ""),
                     Mode::Decks);
}

// ---------------------------------------------------------------- decks

void App::on_decks(const Input& in) {
    int n = (int)rows_.size();
    const int visible = 8;  // as draw_decks shows
    if (in.down & K_DOWN && n) sel_ = (sel_ + 1) % n;
    if (in.down & K_UP && n) sel_ = (sel_ - 1 + n) % n;
    if (in.down & K_R && n) sel_ = std::min(n - 1, sel_ + visible);
    if (in.down & K_L && n) sel_ = std::max(0, sel_ - visible);
    if ((in.down & (K_LEFT | K_RIGHT)) && n && rows_[sel_].has_children) {
        int64_t id = rows_[sel_].id;
        auto it = std::find(collapsed_local_.begin(), collapsed_local_.end(), id);
        bool want_collapsed = (in.down & K_LEFT) != 0;
        if (rows_[sel_].collapsed != want_collapsed) {
            if (it == collapsed_local_.end()) collapsed_local_.push_back(id);
            else collapsed_local_.erase(it);
            build_rows();
        }
    }
    if (sel_ < list_scroll_) list_scroll_ = sel_;
    if (sel_ >= list_scroll_ + visible) list_scroll_ = sel_ - visible + 1;

    Button study{{10, 150, 145, 44}, "Study", "", "A"};
    Button sync{{165, 150, 145, 44}, "Sync", "", "X"};
    Button media{{10, 200, 145, 32}, "Deck…", "", "Y"};
    Button sett{{165, 200, 145, 32}, "Settings", "", "SEL"};
    auto touched = [&](const Button& b) { return in.touch_down && hit(b.r, in.tx, in.ty); };
    if (((in.down & K_A) || touched(study)) && n) start_review(rows_[sel_].id);
    else if ((in.down & K_X) || touched(sync)) sync_flow();
    else if (((in.down & K_Y) || touched(media)) && n) open_deck_menu(rows_[sel_].id, Mode::Decks);
    else if ((in.down & K_SELECT) || touched(sett)) {
        setting_sel_ = 0;
        mode_ = Mode::Settings;
    }
}

void App::draw_header(Canvas& c, const std::string& title, const std::string& right) {
    const Theme& t = theme(settings_.night);
    c.fill_rect(0, 0, c.width(), 24, t.panel);
    c.fill_rect(0, 24, c.width(), 1, t.border);
    text(c, fonts_, 18, 3, title, 15, t.text, FACE_SANS_BOLD);
    if (season_)
        draw_icon(c, season_->icon, 18 + (int)text_w(fonts_, title, 15, FACE_SANS_BOLD) + 12, 12, settings_.night);
    if (!right.empty()) text(c, fonts_, c.width() - 18 - text_w(fonts_, right, 13), 5, right, 13, t.dim);
}

void App::refresh_sync_state() {
    if (engine_ && engine_->is_open()) sync_state_ = eng()->sync_state();
}

const Canvas* App::deck_scene() {
    if (!season_) return nullptr;
    std::string key = std::string(season_->name) + (settings_.night ? "/night" : "/day");
    if (key != scene_key_) {
        scene_key_ = key;
        const Theme& t = theme(settings_.night);
        scene_ = std::make_unique<Canvas>();
        scene_back_ = std::make_unique<Canvas>();
        scene_mid_ = std::make_unique<Canvas>();
        scene_->resize(400, 240, t.bg);
        draw_scene(*scene_, season_, settings_.night, t.bg, scene_back_.get(), scene_mid_.get());
    }
    return scene_.get();
}

bool App::stereo(float depth, Canvas& left, Canvas& right) {
    if (mode_ != Mode::Decks || trans_old_top_ || depth <= 0) return false;
    const Canvas* front = deck_scene();
    if (!front || !scene_back_ || !scene_mid_) return false;
    // pixels each layer moves, per eye: the sky furthest back
    auto px = [&](float k) { return (int)std::lround(k * depth); };
    const Canvas& base = fx_base_ ? *fx_base_ : top;  // without the particles
    compose_eye(left, top, base, *front, *scene_mid_, *scene_back_, px(3), px(1.5f), px(3), px(5), sel_bar_, px(1.5f));
    compose_eye(right, top, base, *front, *scene_mid_, *scene_back_, -px(3), -px(1.5f), -px(3), -px(5), sel_bar_,
                -px(1.5f));
    return true;
}

void App::set_stereo_depth(float depth) {
    if ((depth > 0) != (stereo_depth_ > 0)) dirty = true;  // particles change between behind and over the list
    stereo_depth_ = depth;
}

void App::draw_decks() {
    const Theme& t = theme(settings_.night);
    if (const Canvas* scene = deck_scene()) top = *scene;
    else top.resize(400, 240, t.bg);
    char clock[32];
    time_t now = (time_t)(pf_.local_clock_ms() / 1000);
    struct tm tmv;
    gmtime_r(&now, &tmv);
    strftime(clock, sizeof clock, "%a %H:%M", &tmv);
    draw_header(top, "Decks", clock);
    const int row_h = 23, visible = 8;  // leaves a margin at the bottom
    text(top, fonts_, 256, 28, "New", 11, t.new_c, FACE_SANS_BOLD);
    text(top, fonts_, 296, 28, "Learn", 11, t.learn_c, FACE_SANS_BOLD);
    text(top, fonts_, 338, 28, "Due", 11, t.review_c, FACE_SANS_BOLD);
    // the highlight glides to the chosen row; a row's text is white while it's over it
    float hl = 42 + glide(deck_glide_, (float)sel_ * row_h, row_h * visible) - list_scroll_ * row_h;
    if (!rows_.empty()) {
        top.push_clip({0, 42, 400, row_h * visible});
        top.fill_round_rect(14, (int)std::lround(hl), 372, row_h - 1, 6, t.accent);  // 14 px margins
        top.pop_clip();
        int y0 = std::max(42, (int)std::lround(hl)), y1 = std::min(42 + row_h * visible, (int)std::lround(hl) + row_h - 1);
        sel_bar_ = {14, y0, 372, std::max(0, y1 - y0)};
    } else {
        sel_bar_ = {0, 0, 0, 0};
    }
    for (int i = 0; i < visible && list_scroll_ + i < (int)rows_.size(); i++) {
        const DeckRow& r = rows_[list_scroll_ + i];
        int y = 42 + i * row_h;
        bool selected = std::fabs(y - hl) < row_h / 2.0f;
        uint32_t tc = selected ? t.accent_text : t.text;
        int x = 22 + r.depth * 12;
        if (r.has_children) text(top, fonts_, (float)x, (float)y + 3, r.collapsed ? "▸" : "▾", 13, selected ? tc : t.dim);
        text(top, fonts_, (float)x + 12, (float)y + 3, fit(fonts_, r.name, 14, 240 - x), 14, tc);
        auto num = [&](uint32_t v, float cx, uint32_t col) {
            std::string s = std::to_string(v);
            uint32_t c = v == 0 ? (selected ? rgba(255, 255, 255, 120) : t.border) : (selected ? tc : col);
            text(top, fonts_, cx - text_w(fonts_, s, 14) / 2, (float)y + 3, s, 14, c);
        };
        num(r.counts.new_count, 268, t.new_c);
        num(r.counts.learn_count, 312, t.learn_c);
        num(r.counts.review_count, 350, t.review_c);
    }
    if (rows_.empty()) text_centered(top, fonts_, {0, 100, 400, 30}, "No decks yet. Press X to sync.", 15, t.dim);
    if ((int)rows_.size() > visible) {
        int bar_h = row_h * visible * visible / (int)rows_.size();
        int bar_y = 42 + (row_h * visible - bar_h) * list_scroll_ / std::max(1, (int)rows_.size() - visible);
        top.fill_round_rect(389, bar_y, 3, bar_h, 1, t.border);
    }

    bottom.resize(320, 240, t.bg);
    if (!rows_.empty()) {
        const DeckRow& r = rows_[sel_];
        std::string full = r.full_name;
        float y = paragraph(bottom, fonts_, 12, 10, 296, full, 15, t.text, FACE_SANS_BOLD, 1.25f);
        std::string due = std::to_string(r.counts.new_count) + " new · " + std::to_string(r.counts.learn_count) +
                          " learning · " + std::to_string(r.counts.review_count) + " due";
        text(bottom, fonts_, 12, y + 2, due, 13, t.dim);
        if (preset_deck_ != r.id) {
            preset_deck_ = r.id;
            preset_name_ = eng()->deck_preset(r.id);
        }
        if (!preset_name_.empty())
            text(bottom, fonts_, 12, y + 20, fit(fonts_, "Preset: " + preset_name_, 12, 296), 12, t.dim);
    }
    if (!status_.empty()) text(bottom, fonts_, 12, 128, fit(fonts_, status_, 12, 296), 12, t.dim);
    {
        // when this collection last synced, and what's waiting to go
        const SyncState& st = sync_state_;
        std::string line;
        if (!st.last_sync_ms) {
            line = "Not synced yet";
        } else {
            int32_t west = settings_.minutes_west.value_or(0);
            time_t local = (time_t)((st.last_sync_ms - (int64_t)west * 60000) / 1000);
            time_t now = (time_t)(pf_.local_clock_ms() / 1000);
            struct tm a, b;
            gmtime_r(&local, &a);
            gmtime_r(&now, &b);
            char when[32];
            if (a.tm_yday == b.tm_yday && a.tm_year == b.tm_year) strftime(when, sizeof when, "%H:%M", &a);
            else if (now - local < 6 * 86400) strftime(when, sizeof when, "%a %H:%M", &a);
            else strftime(when, sizeof when, "%d %b", &a);
            line = std::string("Synced ") + when;
        }
        uint32_t col = t.dim;
        if (st.reviews > 0) {
            line += "  ·  " + std::to_string(st.reviews) + (st.reviews == 1 ? " review" : " reviews") + " to sync";
            col = t.learn_c;
        } else if (st.changed) {
            line += "  ·  changes to sync";
            col = t.learn_c;
        } else if (st.last_sync_ms) {
            line += "  ·  up to date";
        }
        text(bottom, fonts_, 12, 110, fit(fonts_, line, 12, 296), 12, col, FACE_SANS_BOLD);
    }
    button(bottom, fonts_, {{10, 150, 145, 44}, "Study", "", "A"}, settings_.night);
    button(bottom, fonts_, {{165, 150, 145, 44}, "Sync", "", "X", t.good}, settings_.night);
    button(bottom, fonts_, {{10, 200, 145, 32}, "Deck…", "", "Y", t.hard}, settings_.night);
    button(bottom, fonts_, {{165, 200, 145, 32}, "Settings", "", "SEL", t.hard}, settings_.night);
    if (confirm_quit_) {
        ui::begin_buttons();  // only this question's buttons can be pressed
        bottom.resize(320, 240, t.bg);
        text_centered(bottom, fonts_, {0, 22, 320, 30}, "Quit Clamshell?", 20, t.text, FACE_SANS_BOLD);
        int waiting = sync_state_.reviews;
        std::string note = waiting > 0 ? "Your reviews are saved. " + std::to_string(waiting) +
                                             (waiting == 1 ? " is" : " are") + " waiting to sync next time."
                                       : "Your reviews are saved.";
        auto lines = wrap(fonts_, note, 13, 280);
        for (size_t i = 0; i < lines.size() && i < 2; i++)
            text_centered(bottom, fonts_, {0, 56 + (int)i * 17, 320, 17}, lines[i], 13, t.dim);
        button(bottom, fonts_, {QUIT_BTN, "Quit", "", "A", t.again}, settings_.night);
        button(bottom, fonts_, {STAY_BTN, "Keep studying", "", "B", t.hard}, settings_.night);
    }
}

// ---------------------------------------------------------------- deck menu

void App::select_deck(int64_t id) {
    for (size_t i = 0; i < rows_.size(); i++)
        if (rows_[i].id == id) {
            sel_ = (int)i;
            const int visible = 8;
            if (sel_ < list_scroll_) list_scroll_ = sel_;
            if (sel_ >= list_scroll_ + visible) list_scroll_ = sel_ - visible + 1;
        }
}

void App::open_deck_menu(int64_t deck_id, Mode ret) {
    deck_menu_deck_ = deck_id;
    deck_menu_return_ = ret;
    deck_menu_name_ = eng()->deck_name(deck_id);
    bool filtered = false, any_filtered = false;
    for (const DeckEntry& d : eng()->decks()) {
        if (d.filtered) any_filtered = true;
        if (d.id == deck_id) filtered = d.filtered;
    }
    auto remembered = [&](const char* id, int def) {
        auto it = menu_values_.find(id);
        return it == menu_values_.end() ? def : it->second;
    };
    std::vector<MenuItem> m;
    if (filtered) {
        m.push_back({"rebuild", "Rebuild this filtered deck",
                     "Gathers this filtered deck's cards again with its search, as Rebuild does on desktop."});
        m.push_back({"empty", "Empty this filtered deck", "Returns its cards to their own decks."});
    } else {
        m.push_back({"ahead", "Study ahead", "Review cards due in the next few days (a Custom Study Session deck, "
                     "as on desktop). Their next intervals are worked out from today.",
                     remembered("ahead", 1), 1, 30, 1, "days", "day"});
        m.push_back({"cram", "Cram", "Go through this deck's cards in random order without changing when they're "
                     "next due (a Custom Study Session deck).",
                     remembered("cram", 100), 20, 2000, 20, "cards", "card"});
        m.push_back({"forgot", "Review forgotten cards", "Again the cards you pressed Again on in the last few days.",
                     remembered("forgot", 1), 1, 30, 1, "days", "day"});
        m.push_back({"more_new", "More new cards today", "Raise today's new card limit for this deck.",
                     remembered("more_new", 10), 5, 500, 5, "", "", true});
        m.push_back({"more_review", "More reviews today", "Raise today's review limit for this deck.",
                     remembered("more_review", 50), 10, 2000, 10, "", "", true});
        m.push_back({"preview", "Preview new cards", "See cards added recently, without scheduling them.",
                     remembered("preview", 1), 1, 30, 1, "days", "day"});
    }
    m.push_back({"optimise_today", "Optimise images: today's cards",
                 "Makes a quick-loading copy of every image on the cards due today, with a progress bar. Do it in "
                 "the morning and the day's reviews never wait on the SD card. Copies stay on this 3DS only; "
                 "your collection is untouched."});
    m.push_back({"optimise_deck", "Optimise images: the whole deck",
                 "The same for every card in the deck. A big deck can take a long time; B stops, and what's done "
                 "stays done."});
    m.push_back({"get_images", "Download missing images",
                 "Fetches this deck's images that aren't on the SD card yet from the sync server."});
    if (any_filtered) {
        m.push_back({"rebuild_all", "Rebuild all filtered decks", "Rebuilds every filtered deck in the collection."});
        m.push_back({"empty_all", "Empty all filtered decks",
                     "Returns the cards of every filtered deck to their own decks."});
    }
    deck_menu_ = m;
    deck_menu_sel_ = 0;
    deck_menu_scroll_ = 0;
    mode_ = Mode::DeckMenu;
    dirty = true;
}

std::string App::menu_value_text(const MenuItem& it) const {
    if (it.max <= 0) return "";
    std::string n = (it.plus ? "+" : "") + std::to_string(it.value);
    if (!it.unit.empty()) n += " " + (it.value == 1 ? it.unit1 : it.unit);
    return "‹ " + n + " ›";
}

void App::on_deck_menu(const Input& in) {
    int n = (int)deck_menu_.size();
    if (in.down & (K_B | K_START) || !n || (in.touch_down && hit({20, 200, 280, 32}, in.tx, in.ty))) {
        build_rows();
        mode_ = deck_menu_return_ == Mode::Done ? Mode::Done : Mode::Decks;
        dirty = true;
        return;
    }
    if (in.down & K_DOWN) deck_menu_sel_ = (deck_menu_sel_ + 1) % n;
    if (in.down & K_UP) deck_menu_sel_ = (deck_menu_sel_ + n - 1) % n;
    const int visible = 9;
    // touch: the rows on the top screen can't be touched; the bottom has the buttons
    MenuItem& it = deck_menu_[deck_menu_sel_];
    int delta = (in.down & K_RIGHT) ? 1 : (in.down & K_LEFT) ? -1 : 0;
    if (in.down & K_R) delta = 5;
    if (in.down & K_L) delta = -5;
    if (delta && it.max > 0) {
        it.value = std::clamp(it.value + delta * it.step, it.min, it.max);
        menu_values_[it.id] = it.value;
    }
    if (deck_menu_sel_ < deck_menu_scroll_) deck_menu_scroll_ = deck_menu_sel_;
    if (deck_menu_sel_ >= deck_menu_scroll_ + visible) deck_menu_scroll_ = deck_menu_sel_ - visible + 1;
    bool go = (in.down & K_A) || (in.touch_down && hit({20, 150, 280, 44}, in.tx, in.ty));
    if (go) {
        MenuItem chosen = it;
        run_deck_menu_item(chosen);
    }
    dirty = true;
}

void App::run_deck_menu_item(const MenuItem& it) {
    int64_t deck = deck_menu_deck_;
    std::string err;
    auto back_to_decks = [&] {
        build_rows();
        select_deck(deck);
        mode_ = Mode::Decks;
    };
    if (it.id == "rebuild" || it.id == "empty") {
        int cards = 0;
        bool ok = false, rebuild = it.id == "rebuild";
        Engine* e = eng();
        run_busy(rebuild ? "Rebuilding…" : "Emptying…", deck_menu_name_, [&] {
            ok = rebuild ? e->rebuild_filtered(deck, cards, err) : e->empty_filtered(deck, err);
        });
        back_to_decks();
        if (!ok) show_message(it.id == "rebuild" ? "Couldn't rebuild" : "Couldn't empty", err, Mode::Decks);
        else if (it.id == "rebuild")
            status_ = deck_menu_name_ + ": rebuilt, " + std::to_string(cards) + (cards == 1 ? " card" : " cards");
        else
            status_ = deck_menu_name_ + ": emptied";
    } else if (it.id == "rebuild_all" || it.id == "empty_all") {
        filtered_all(it.id == "rebuild_all");
    } else if (it.id == "optimise_today" || it.id == "optimise_deck") {
        start_optimise(deck, deck_menu_name_, it.id == "optimise_deck");
    } else if (it.id == "get_images") {
        back_to_decks();
        media_flow(deck, false);
    } else {
        CustomStudy cs;
        cs.value = it.value;
        cs.kind = it.id == "ahead"       ? CustomStudy::Ahead
                  : it.id == "cram"      ? CustomStudy::Cram
                  : it.id == "forgot"    ? CustomStudy::Forgotten
                  : it.id == "more_new"  ? CustomStudy::MoreNew
                  : it.id == "more_review" ? CustomStudy::MoreReviews
                                           : CustomStudy::Preview;
        int64_t study = deck;
        bool ok = false;
        Engine* e = eng();
        run_busy("Custom study…", deck_menu_name_, [&] { ok = e->custom_study(deck, cs, study, err); });
        if (!ok) {
            back_to_decks();
            show_message("Custom study", err, Mode::Decks);
            return;
        }
        build_rows();
        select_deck(study);
        start_review(study);
    }
}

void App::filtered_all(bool rebuild) {
    int decks = 0, cards = 0;
    std::string errors;
    std::vector<DeckEntry> todo;
    for (const DeckEntry& d : eng()->decks())
        if (d.filtered) todo.push_back(d);
    std::atomic<int> at{0};
    Engine* e = eng();
    run_busy(
        rebuild ? "Rebuilding filtered decks…" : "Emptying filtered decks…", "",
        [&] {
            for (const DeckEntry& d : todo) {
                std::string err;
                int n = 0;
                bool ok = rebuild ? e->rebuild_filtered(d.id, n, err) : e->empty_filtered(d.id, err);
                if (ok) {
                    decks++;
                    cards += n;
                } else {
                    errors += d.full_name + ": " + err + "\n";
                }
                at++;
            }
        },
        [&](std::string& d) {
            int i = at;
            d = std::to_string(std::min(i + 1, (int)todo.size())) + " of " + std::to_string(todo.size());
            return todo.empty() ? -1.0f : (float)i / todo.size();
        });
    build_rows();
    mode_ = Mode::Decks;
    std::string done = rebuild ? "Rebuilt " + std::to_string(decks) + (decks == 1 ? " deck, " : " decks, ") +
                                     std::to_string(cards) + (cards == 1 ? " card" : " cards")
                               : "Emptied " + std::to_string(decks) + (decks == 1 ? " filtered deck" : " filtered decks");
    if (!errors.empty()) show_message(done, errors, Mode::Decks);
    else status_ = done;
}

void App::draw_deck_menu() {
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    draw_header(top, fit(fonts_, deck_menu_name_, 15, 360), "");
    const int visible = 9;
    float hl = 29 + glide(menu_glide_, deck_menu_sel_ * 23.0f, 23 * visible) - deck_menu_scroll_ * 23;
    top.push_clip({0, 29, 400, 23 * visible});
    top.fill_round_rect(10, (int)std::lround(hl), 380, 22, 6, t.accent);
    top.pop_clip();
    for (int i = 0; i < visible && deck_menu_scroll_ + i < (int)deck_menu_.size(); i++) {
        const MenuItem& it = deck_menu_[deck_menu_scroll_ + i];
        int y = 29 + i * 23;
        bool sel = std::fabs(y - hl) < 11.5f;
        uint32_t tc = sel ? t.accent_text : t.text;
        text(top, fonts_, 20, (float)y + 3, it.label, 14, tc);
        std::string v = menu_value_text(it);
        if (!v.empty()) text(top, fonts_, 380 - text_w(fonts_, v, 14), (float)y + 3, v, 14, tc);
    }
    if ((int)deck_menu_.size() > visible) {
        int n = (int)deck_menu_.size();
        int bar_h = 23 * visible * visible / n;
        int bar_y = 29 + (23 * visible - bar_h) * deck_menu_scroll_ / std::max(1, n - visible);
        top.fill_round_rect(393, bar_y, 3, bar_h, 1, t.border);
    }
    bottom.resize(320, 240, t.bg);
    if (!deck_menu_.empty()) paragraph(bottom, fonts_, 12, 10, 296, deck_menu_[deck_menu_sel_].help, 13, t.text);
    const MenuItem& it = deck_menu_[deck_menu_sel_];
    std::string action = it.max > 0 ? (it.id.rfind("more_", 0) == 0 ? "Add and study" : "Start") : "Go";
    button(bottom, fonts_, {{20, 150, 280, 44}, action, "", "A"}, settings_.night);
    button(bottom, fonts_, {{20, 200, 280, 32}, "Back", "", "B", t.hard}, settings_.night);
    if (it.max > 0) text(bottom, fonts_, 12, 130, "◀ ▶ change   L R by more", 12, t.dim);
}

// ---------------------------------------------------------------- optimise images

static bool is_image_name(const std::string& n) {
    size_t dot = n.rfind('.');
    if (dot == std::string::npos) return false;
    std::string ext = n.substr(dot + 1);
    for (auto& c : ext) c = (char)tolower((unsigned char)c);
    for (const char* e : {"png", "jpg", "jpeg", "gif", "webp", "svg", "bmp"})
        if (ext == e) return true;
    return false;
}

void App::start_optimise(int64_t deck_id, const std::string& name, bool whole_deck) {
    if (g_image_cache_dir.empty()) {
        show_message("Optimise images", "There's no image cache folder on this device.", Mode::Decks);
        return;
    }
    auto job = std::make_shared<OptimiseJob>();
    job->deck = name;
    job->whole_deck = whole_deck;
    job->started_ms = pf_.local_clock_ms();
    optimise_ = job;
    optimise_drawn_ = -2;
    mode_ = Mode::Optimise;
    dirty = true;
    Engine* e = eng();
    std::string dir = media_dir_;
    // which images: asked of the collection on worker_, then made on prep_
    // (decoding needs its big stack)
    worker_.submit([this, e, job, deck_id, whole_deck, dir] {
        std::vector<std::string> names;
        try {
            if (whole_deck) {
                names = e->deck_media_names(deck_id);
            } else {
                std::string err;
                if (e->start(deck_id, err)) names = e->media_names(e->todays_card_ids(5000));
            }
        } catch (const std::exception&) {
        }
        std::vector<std::string> images;
        std::set<std::string> seen;
        for (auto& n : names)
            if (is_image_name(n) && seen.insert(n).second) images.push_back(n);
        // Images not on the SD card are left out (missing_files: quick for a few
        // hundred names, one listing of every subfolder for more).
        if (!images.empty()) {
            auto missing = missing_files(images, dir);
            std::set<std::string> gone(missing.begin(), missing.end());
            images.erase(std::remove_if(images.begin(), images.end(), [&](auto& n) { return gone.count(n) > 0; }),
                         images.end());
            job->missing = (int)gone.size();
        }
        job->total = (int)images.size();
        prep_.submit([job, images, dir] {
            for (const std::string& n : images) {
                if (job->cancel) break;
                int r = cache_media_image(dir, n);
                if (r == 1) job->made++;
                else if (r == 0) job->had++;
                else job->failed++;
                job->done++;
            }
            job->finished = true;
        });
    });
}

void App::on_optimise(const Input& in) {
    auto job = optimise_;
    if (!job) {
        mode_ = Mode::Decks;
        return;
    }
    if ((in.down & K_B) || (in.touch_down && hit({20, 150, 280, 50}, in.tx, in.ty))) {
        job->cancel = true;
        dirty = true;
    }
    if (job->finished) {
        optimise_.reset();
        int made = job->made, had = job->had, failed = job->failed, total = job->total, done = job->done;
        int secs = (int)((pf_.local_clock_ms() - job->started_ms) / 1000);
        std::string body;
        int missing = job->missing;
        if (total == 0 && !missing) {
            body = job->whole_deck ? "This deck's cards have no images." : "Today's cards have no images.";
        } else {
            body = std::to_string(made) + (made == 1 ? " image" : " images") + " optimised";
            if (had) body += ", " + std::to_string(had) + " already done";
            body += ".";
            if (failed) body += " " + std::to_string(failed) + " couldn't be read.";
            if (missing)
                body += " " + std::to_string(missing) + (missing == 1 ? " isn't" : " aren't") +
                        " on the SD card yet: Download missing images, in the deck menu, fetches them.";
            if (done < total) body += "\n\nStopped after " + std::to_string(done) + " of " + std::to_string(total) + ".";
            body += "\n\nTook " + (secs >= 60 ? std::to_string(secs / 60) + " min " : std::string()) +
                    std::to_string(secs % 60) + " s.";
        }
        build_rows();
        show_message(job->cancel ? "Optimising stopped" : "Images optimised", body, Mode::Decks);
        return;
    }
    // redraw as it moves on (and each second, for the time)
    int now = job->done * 1000 + (int)((pf_.local_clock_ms() - job->started_ms) / 1000) % 1000;
    if (now != optimise_drawn_) {
        optimise_drawn_ = now;
        dirty = true;
    }
}

void App::draw_optimise() {
    const Theme& t = theme(settings_.night);
    auto job = optimise_;
    top.resize(400, 240, t.bg);
    bottom.resize(320, 240, t.bg);
    if (!job) return;
    text_centered(top, fonts_, {0, 40, 400, 30}, "Optimising images", 20, t.text, FACE_SANS_BOLD);
    text_centered(top, fonts_, {20, 72, 360, 20},
                  fit(fonts_, job->deck + (job->whole_deck ? " · whole deck" : " · today's cards"), 14, 360), 14,
                  t.dim);
    int total = job->total, done = job->done;
    Rect bar{40, 110, 320, 18};
    top.fill_round_rect(bar.x, bar.y, bar.w, bar.h, 9, t.panel);
    top.fill_round_rect(bar.x, bar.y, bar.w, 1, 0, t.panel);
    std::string line;
    if (total < 0) {
        line = "Finding the images…";
    } else {
        int w = total ? bar.w * done / total : bar.w;
        if (w > 0) top.fill_round_rect(bar.x, bar.y, std::max(w, 18), bar.h, 9, t.accent);
        line = std::to_string(done) + " of " + std::to_string(total);
        int64_t el = pf_.local_clock_ms() - job->started_ms;
        if (done >= 3 && done < total) {
            int64_t left = el * (total - done) / done / 1000;
            line += "  ·  about " + (left >= 60 ? std::to_string(left / 60) + " min" : std::to_string(left) + " s") +
                    " left";
        }
    }
    text_centered(top, fonts_, {0, 136, 400, 20}, line, 15, t.text);
    std::string counts = std::to_string((int)job->made) + " made  ·  " + std::to_string((int)job->had) +
                         " already done" + (job->missing ? "  ·  " + std::to_string((int)job->missing) + " not on the SD card" : "");
    text_centered(top, fonts_, {0, 160, 400, 20}, counts, 13, t.dim);
    paragraph(bottom, fonts_, 16, 16, 288,
              "You can close the lid; it carries on when you open it. What's done stays done if you stop.", 13,
              t.dim);
    button(bottom, fonts_, {{20, 150, 280, 50}, job->cancel ? "Stopping…" : "Stop", "", "B", t.hard},
           settings_.night);
}

// ---------------------------------------------------------------- review

// Anki's flag colours, in flag order 1-7
static const struct {
    const char* name;
    uint8_t r, g, b;
} FLAGS[] = {{"red", 230, 60, 60},   {"orange", 245, 150, 40}, {"green", 60, 170, 80},  {"blue", 60, 120, 230},
             {"pink", 240, 110, 190}, {"turquoise", 40, 190, 190}, {"purple", 150, 90, 210}};


void App::start_review(int64_t deck_id) {
    cancel_prefetch();
    prefetch_due_ = false;
    STEP_MARK();
    deck_id_ = deck_id;
    progress("Loading…", "Building today's queue");
    std::string err;
    if (!eng()->start(deck_id, err)) {
        show_message("Couldn't open the deck", err, Mode::Decks);
        return;
    }
    STEP_TIME("queue build");
    // fetch images for today's cards only (works the same for filtered decks);
    // Y on the deck list fetches a whole deck
    if (settings_.auto_media && !settings_.hkey.empty()) {
        auto missing = missing_files(eng()->media_names(eng()->todays_card_ids()), media_dir_);
        STEP_TIME("image check");
        if (!missing.empty()) fetch_media(missing, true);
        STEP_TIME("image download");
    }
    reviewed_ = 0;
    next_card();
}

void App::next_card() {
    STEP_MARK();
    std::string err;
    card_ = eng()->next(counts_, next_id_, err, prefetch_ ? prefetch_->card_id : 0);
    can_undo_ = eng()->can_undo();
    present_card(err);
}

void App::present_card(const std::string& err) {
    ahead_.reset();  // (a job still running finishes on its own, unused)
    // ZR's "show extra sections" lasts for one card; every card starts with its own sections closed
    reveal_now_ = false;
    pending_reveal_ = false;
    collect_prefetch();
    if (card_ && card_->prepared && prefetch_ && prefetch_->card_id == card_->id) {
        // details the engine left out because the app already rendered this card
        const StudyCard& p = prefetch_->card;
        card_->note_id = p.note_id;
        card_->notetype_id = p.notetype_id;
        card_->notetype = p.notetype;
        card_->deck_id = p.deck_id;
        card_->question = p.question;
        card_->answer = p.answer;
        card_->css = p.css;
        card_->ord = p.ord;
        card_->flags = p.flags;
        card_->marked = p.marked;
    } else if (card_ && card_->prepared) {
        // shouldn't happen, but render it rather than show nothing
        cancel_prefetch();
        if (auto full = eng()->render(card_->id)) {
            full->kind = card_->kind;
            full->labels = card_->labels;
            card_ = full;
        }
    }
    if (!card_) {
        if (!err.empty()) {
            show_message("Couldn't load the next card", err, Mode::Decks);
            return;
        }
        mode_ = Mode::Done;
        done_ms_ = pf_.local_clock_ms();
        sfx(Sfx::Finish);
        dirty = true;
        return;
    }
    clear_scratch();
    card_note_.clear();
    zoom_open_ = false;
    card_marked_ = card_->marked;
    current_mid_ = card_->notetype_id;
    current_nt_name_ = card_->notetype;
    menu_open_ = false;
    labels_ = card_->labels;
    STEP_TIME("  next states");
    answer_shown_ = false;
    prefetch_due_ = false;
    if (prefetch_ && prefetch_->card_id == card_->id) {
        rendered_ = std::move(prefetch_->rendered);
        script_ = std::move(prefetch_->script);
        // what its script stored while being prepared joins the session's storage
        for (auto& [k, v] : prefetch_->storage) js_storage_[k] = v;
        if (script_) script_->set_storage(js_storage_);
        current_html_ = std::move(prefetch_->html);
        std::swap(view_, prefetch_->view);
        cancel_prefetch();
        dirty = true;
        STEP_TIME("  prefetched");
    } else if (!force_present_) {
        // Not prepared yet: prepare it in the background (images, script,
        // layout) and say so, rather than hold up the main loop, which has to
        // keep answering the system (closing the lid, HOME).
        if (!(prefetch_job_ && prefetch_job_->card_id == card_->id)) {
            cancel_prefetch();
            auto job = std::make_shared<PrefetchJob>();
            job->card_id = card_->id;
            prefetch_job_ = job;
            prepare_prefetch(job, *card_);
        }
        loading_card_ = true;
        mode_ = Mode::Review;
        dirty = true;
        return;
    } else {
        // (its preparation failed: do it here)
        force_present_ = false;
        cancel_prefetch();
        rendered_.question = card_->question;
        rendered_.answer = card_->answer;
        rendered_.css = card_->css;
        rendered_.ord = card_->ord;
        STEP_TIME("  template");
        script_.reset();
        if (settings_.run_scripts) {
            script_ = std::make_unique<js::CardScript>();
            current_html_ = script_->run(rendered_.question, js_storage_);
        } else {
            current_html_ = rendered_.question;
        }
        STEP_TIME("  card script");
        render_current();
        STEP_TIME("  layout+draw");
    }
    loading_card_ = false;
    scroll_ = 0;
    shown_at_ms_ = pf_.local_clock_ms();
    mode_ = Mode::Review;
    dirty = true;
    has_extra_ = has_hidden_sections(rendered_.answer);
    start_answer_ahead();
    // templates that go straight to the back (AnKing's autoflip for one-by-one clozes)
    if (script_ && script_->take_answer_request()) show_answer();
}

CardViewOptions App::view_options() const {
    CardViewOptions opt;
    opt.media_dir = media_dir_;
    std::string fonts = pf_.fonts_dir();
    opt.emoji_dir = fonts.substr(0, fonts.rfind('/')) + "/emoji";  // beside the fonts
    opt.text_zoom = settings_.text_zoom;
    opt.night_mode = settings_.night;
    opt.reveal_hidden = answer_shown_ && reveal_now_;  // extra sections belong to the answer side
    return opt;
}

void App::free_for_card() {
    prep_.wait();
    cancel_prefetch();
    clear_media_image_cache();
    note("Memory ran out showing a card; freed the prepared cards and images, and tried again");
}

void App::render_current() {
    try {
        view_->render(current_html_, rendered_.css, rendered_.ord, view_options());
    } catch (const std::bad_alloc&) {
        free_for_card();
        view_->render(current_html_, rendered_.css, rendered_.ord, view_options());
    }
    dirty = true;
    zoom_dirty_ = true;
    if (zoom_open_) clamp_zoom();
#ifdef ANKI3DS_SELFTEST
    if (FILE* f = fopen((pf_.data_dir() + "/timing.txt").c_str(), "ab")) {
        const Canvas& cv = view_->canvas();
        fprintf(f, "render night=%d view=%p px=%08x\n", (int)settings_.night, (void*)view_.get(),
                cv.data()[(size_t)std::min(cv.height() - 1, 200) * cv.width() + 10]);
        fclose(f);
    }
#endif
}

void App::cancel_prefetch() {
    prefetch_.reset();
    prefetch_job_.reset();  // a job still running finishes on its own, unused
}

void App::settle_prep() {
    prep_.wait();
    collect_prefetch();
}

void App::collect_prefetch() {
    if (!prefetch_job_ || !prefetch_job_->done) return;
    auto job = std::move(prefetch_job_);
    char line[64];
    snprintf(line, sizeof line, "prepared next card in the background: %.0f ms", job->ms);
    STEP_NOTE(line);
    if (job->result) prefetch_ = std::move(job->result);
}

// The likely next card: Anki renders it on worker_, then prep_ decodes its
// images, runs its script and lays it out. Nothing here waits.
void App::start_prefetch() {
    prefetch_due_ = false;
    if (!next_id_ || (prefetch_ && prefetch_->card_id == next_id_)) return;
    if (prefetch_job_ && prefetch_job_->card_id == next_id_) return;
    cancel_prefetch();
    auto job = std::make_shared<PrefetchJob>();
    job->card_id = next_id_;
    prefetch_job_ = job;
    Engine* e = engine_.get();
    int64_t id = next_id_;
    CardViewOptions opt = view_options();
    opt.reveal_hidden = false;  // question side
    bool scripts = settings_.run_scripts;
    std::string dir = media_dir_;
    auto storage = js_storage_;
    worker_.submit([this, e, id, job, opt, scripts, dir, storage] {
        std::optional<StudyCard> c;
        try {
            c = e->render(id);
        } catch (const std::exception&) {
        }
        if (!c) {
            job->done = true;
            return;
        }
        submit_prep(job, *c, opt, scripts, dir, storage);
    });
}

void App::prepare_prefetch(std::shared_ptr<PrefetchJob> job, const StudyCard& c) {
    CardViewOptions opt = view_options();
    opt.reveal_hidden = false;  // question side
    submit_prep(job, c, opt, settings_.run_scripts, media_dir_, js_storage_);
}

// Any thread: everything it needs is passed in.
void App::submit_prep(std::shared_ptr<PrefetchJob> job, StudyCard c, CardViewOptions opt, bool scripts,
                      std::string dir, std::map<std::string, std::string> storage) {
    prep_.submit([this, job, c, opt, scripts, dir, storage] {
        int64_t t0 = pf_.local_clock_ms();
        try {
        preload_media_images(dir, c.question + c.answer);
        auto p = std::make_unique<Prefetch>();
        p->card_id = c.id;
        p->card = c;
        p->rendered.question = c.question;
        p->rendered.answer = c.answer;
        p->rendered.css = c.css;
        p->rendered.ord = c.ord;
        p->storage = storage;
        if (scripts) {
            p->script = std::make_unique<js::CardScript>();
            p->html = p->script->run(p->rendered.question, p->storage);
        } else {
            p->html = p->rendered.question;
        }
        p->view = std::make_unique<CardView>(fonts_);
        p->view->render(p->html, p->rendered.css, p->rendered.ord, opt);
        job->result = std::move(p);
        } catch (const std::exception&) {
            job->result.reset();  // out of memory: the card is prepared when it comes up instead
        }
        job->ms = (double)(pf_.local_clock_ms() - t0);
        job->done = true;
    });
}

// The answer of the card on screen, run and laid out on prep_ while the
// question shows. It runs in script_, which the main thread then leaves
// alone until the job is done (settle_prep).
void App::start_answer_ahead() {
    auto a = std::make_shared<AheadJob>();
    a->opts = view_options();
    a->opts.reveal_hidden = reveal_now_;  // as it will be once the answer shows
    ahead_ = a;
    bool scripts = script_ != nullptr;
    a->storage = js_storage_;
    std::string question = rendered_.question, answer = rendered_.answer, css = rendered_.css, dir = media_dir_;
    int ord = rendered_.ord;
    prep_.submit([this, a, scripts, question, answer, css, ord, dir] {
        int64_t t0 = pf_.local_clock_ms();
        try {
            preload_media_images(dir, answer);
            if (scripts) {
                a->script = std::make_unique<js::CardScript>();
                a->script->run(question, a->storage);
                a->html = a->script->show_answer(answer);
            } else {
                a->html = answer;
            }
            a->view = std::make_unique<CardView>(fonts_);
            a->view->render(a->html, css, ord, a->opts);
        } catch (const std::exception&) {
            a->view.reset();  // out of memory: shown the usual way instead
            a->failed = true;
        }
        a->ms = (double)(pf_.local_clock_ms() - t0);
        a->done = true;
    });
}

void App::show_answer() {
    if (loading_card_) return;
    if (ahead_ && !ahead_->done) {  // still being prepared: shown when it's ready (frame)
        pending_reveal_ = true;
        dirty = true;
        return;
    }
    pending_reveal_ = false;
    STEP_MARK();
    if (!answer_shown_) sfx(Sfx::Flip);
    answer_shown_ = true;
    auto a = std::move(ahead_);
    if (a && (a->failed || !a->done)) a.reset();
    if (a) {
        if (!a->done) {
            prep_.wait_until([&] { return a->done.load(); });
            STEP_TIME("answer: waited for it");
        }
        char line[64];
        snprintf(line, sizeof line, "answer prepared in the background: %.0f ms", a->ms);
        STEP_NOTE(line);
        current_html_ = a->html;
        if (a->script) {  // the prepared script, now showing the answer, takes over
            js_storage_ = a->storage;
            script_ = std::move(a->script);
            script_->set_storage(js_storage_);
        }
        CardViewOptions now = view_options();
        if (a->view && now.text_zoom == a->opts.text_zoom && now.night_mode == a->opts.night_mode &&
            now.reveal_hidden == a->opts.reveal_hidden) {
            std::swap(view_, a->view);
            dirty = true;
            zoom_dirty_ = true;
            if (zoom_open_) clamp_zoom();
            STEP_TIME("answer: prepared");
        } else {
            render_current();
            STEP_TIME("answer: layout+draw");
        }
    } else {
        settle_prep();
        current_html_ = script_ ? script_->show_answer(rendered_.answer) : rendered_.answer;
        render_current();
        STEP_TIME("answer: script+layout+draw");
    }
    int anchor = view_->answer_anchor();
    scroll_ = anchor > 60 ? std::min(anchor - 40, max_scroll()) : 0;
    dirty = true;
    prefetch_due_ = true;
}

void App::answer(Rating r) {
    if (!card_ || loading_card_) return;
    uint32_t millis = (uint32_t)std::max<int64_t>(0, pf_.local_clock_ms() - shown_at_ms_);
    flash_rating_ = (int)r;
    flash_ms_ = pf_.local_clock_ms();
    sfx(r == Rating::Again ? Sfx::Again : r == Rating::Hard ? Sfx::Hard : r == Rating::Good ? Sfx::Good : Sfx::Easy);
    // The previous answer is still saving, or the next card is still being
    // prepared: note the rating (and its time) and act on it when ready, so the
    // main loop never stops (see frame).
    bool saving = job_pending_ && !job_done_;
    bool preparing = !prefetch_ && prefetch_job_ && next_id_ && prefetch_job_->card_id == next_id_ &&
                     !prefetch_job_->done;
    if (saving || preparing) {
        pending_rating_ = (int)r;
        pending_millis_ = millis;
        pending_card_ = card_->id;
        dirty = true;
        return;
    }
    answer_now(r, millis);
}

void App::answer_now(Rating r, uint32_t millis) {
    if (!card_) return;
    int64_t rated = card_->id;
    finish_job();  // the previous answer decides which card this is
    // the backend put another card first (a learning card came back, say):
    // that one is on screen now, and the press was meant for the one before
    if (!card_ || mode_ != Mode::Review || card_->id != rated) return;
    STEP_MARK();
    // The card the backend expects next is laid out already: show it now and
    // save the answer on the worker, which also confirms what comes next.
    collect_prefetch();
    bool ahead = prefetch_ && next_id_ && prefetch_->card_id == next_id_;
    if (!ahead) {
        std::string err;
        if (!eng()->answer((int)r, millis, err)) {
            show_message("Couldn't save the answer", err, Mode::Decks);
            return;
        }
        STEP_TIME("answer saved");
        std::string io = eng()->io_stats();
        if (!io.empty()) STEP_NOTE(io.c_str());
        reviewed_++;
        next_card();
        return;
    }
    int64_t shown = next_id_;
    Engine* e = engine_.get();
    int rating = (int)r;
    job_ = AnswerJob{};
    job_.started_ms = pf_.local_clock_ms();
    job_done_ = false;
    job_pending_ = true;
    pending_id_ = shown;
    Platform* pf = &pf_;
    worker_.submit([this, e, pf, rating, millis, shown] {
        AnswerJob& j = job_;  // the worker's alone until job_done_
        try {
            j.ok = e->answer(rating, millis, j.err);
            j.saved_ms = pf->local_clock_ms();
            if (j.ok) {
                j.card = e->next(j.counts, j.next_id, j.err, shown);
                j.can_undo = e->can_undo();
                // (the card after is rendered as a job of its own, so the next rating needn't wait for it)
                j.io = e->io_stats();
            }
        } catch (const std::exception& x) {
            j.ok = false;
            j.err = std::string("ran out of memory (") + x.what() + ")";
        }
        job_done_ = true;
    });
    reviewed_++;
    // the counts until the backend's arrive: one fewer of the kind just answered
    // (an Again on a learning card brings it back, and the backend's numbers say so)
    if (card_->kind == "new" && counts_.new_count) counts_.new_count--;
    else if (card_->kind == "review" && counts_.review_count) counts_.review_count--;
    else if (card_->kind == "learn" && counts_.learn_count && rating > 1) counts_.learn_count--;
    card_ = prefetch_->card;
    card_->labels.clear();  // the intervals arrive with the backend's answer
    card_->prepared = false;
    can_undo_ = true;
    present_card("");
    STEP_TIME("  next card shown");
}

Engine* App::eng() {
    finish_job();
    worker_.wait();  // e.g. a checkpoint
    return engine_.get();
}

void App::finish_job() {
    if (!job_pending_) return;
    while (!job_done_) worker_.wait();
    job_pending_ = false;
    apply_job();
}

void App::apply_job() {
    AnswerJob j = std::move(job_);
    job_ = AnswerJob{};
    int64_t now = pf_.local_clock_ms();
    char line[96];
    snprintf(line, sizeof line, "background: saved %lld ms, next %lld ms",
             (long long)(j.saved_ms - j.started_ms), (long long)(now - j.saved_ms));
    STEP_NOTE(line);
    if (!j.io.empty()) STEP_NOTE(j.io.c_str());
    int64_t shown = pending_id_;
    pending_id_ = 0;
    if (!j.ok) {
        show_message("Couldn't save the answer", j.err, Mode::Decks);
        return;
    }
    counts_ = j.counts;
    next_id_ = j.next_id;
    can_undo_ = j.can_undo;
    if (mode_ != Mode::Review) return;  // left the deck meanwhile
    if (j.card && card_ && j.card->id == shown && card_->id == shown) {
        // as expected: fill in the intervals, and get the card after ready
        card_->labels = j.card->labels;
        card_->kind = j.card->kind;
        labels_ = card_->labels;
        dirty = true;
        cancel_prefetch();
        if (j.next_render) {
            auto job = std::make_shared<PrefetchJob>();
            job->card_id = j.next_render->id;
            prefetch_job_ = job;
            prepare_prefetch(job, *j.next_render);
            next_id_ = j.next_render->id;
            return;
        }
        prefetch_due_ = next_id_ != 0;
        return;
    }
    // Another card is due instead (a learning card came back, say), or none.
    cancel_prefetch();
    card_ = std::move(j.card);
    if (card_ && card_->prepared) {
        if (auto full = eng()->render(card_->id)) {
            full->kind = card_->kind;
            full->labels = card_->labels;
            card_ = full;
        }
    }
    STEP_MARK();
    present_card(j.err);
}

void App::undo() {
    flash_rating_ = 0;
    if (!eng()->can_undo()) return;
    bool was_answer = true;
    std::string err;
    if (!eng()->undo(was_answer, err)) return;
    if (was_answer && reviewed_ > 0) reviewed_--;
    cancel_prefetch();
    status_ = "Undid the last change";
    next_card();
}

int App::max_scroll() const { return std::max(0, view_->content_height() - 240); }

std::vector<Button> App::review_buttons() {
    const Theme& t = theme(settings_.night);
    if (!answer_shown_) return {{{10, 160, 300, 60}, "Show answer", "", "A"}};
    // the face button, and any D-pad or shoulder button given the same rating
    auto keys = [&](const char* face, const char* rating) {
        std::string k = face;
        for (auto& ab : assignable_buttons())
            if (ab.key && action_for(ab.id) == rating && ab.key != ring_key()) k += std::string(" ") + ab.label;
        return k;
    };
    std::vector<Button> b = {
        {{4, 160, 75, 70}, "Again", labels_.size() > 0 ? labels_[0] : "", keys("B", "again"), t.again},
        {{83, 160, 75, 70}, "Hard", labels_.size() > 1 ? labels_[1] : "", keys("Y", "hard"), t.hard},
        {{162, 160, 75, 70}, "Good", labels_.size() > 2 ? labels_[2] : "", keys("A", "good"), t.good},
        {{241, 160, 75, 70}, "Easy", labels_.size() > 3 ? labels_[3] : "", keys("X", "easy"), t.easy},
    };
    return b;
}

void App::clear_scratch() {
    scratch_.resize(320, 240, theme(settings_.night).bg);
    pen_x_ = pen_y_ = -1;
}

static const Rect MORE_BTN{246, 4, 70, 30}, CLEAR_BTN{172, 4, 70, 30}, ZOOM_BTN{172, 4, 70, 30};
static const Rect ZOOM_CLOSE{246, 4, 70, 26};
static const struct { float scale; const char* label; } ZOOMS[] = {{1.2f, "1.2×"}, {1.5f, "1.5×"}, {2.0f, "2×"}, {3.0f, "3×"}};
static Rect zoom_button(int i) { return {8 + i * 48, 4, 44, 26}; }
static const int ZOOM_TOP = 34;  // the magnified view sits below the toolbar

void App::open_zoom() {
    if (!view_) return;
    zoom_open_ = true;
    menu_open_ = false;
    float vw = 320 / zoom_scale_;
    zoom_x_ = (400 - vw) / 2;
    zoom_y_ = (float)scroll_;
    clamp_zoom();
    zoom_dirty_ = true;
    dirty = true;
}

void App::clamp_zoom() {
    float vw = 320 / zoom_scale_, vh = (240 - ZOOM_TOP) / zoom_scale_;
    zoom_x_ = std::clamp(zoom_x_, 0.0f, std::max(0.0f, 400 - vw));
    zoom_y_ = std::clamp(zoom_y_, 0.0f, std::max(0.0f, (float)view_->content_height() - vh));
    // keep the magnified area on the top screen
    int top = (int)zoom_y_, bottom = (int)(zoom_y_ + vh);
    if (top < scroll_) scroll_ = top;
    if (bottom > scroll_ + 240) scroll_ = std::min(bottom - 240, max_scroll());
}

void App::on_zoom(const Input& in) {
    if (in.down & (K_B | K_START)) {
        zoom_open_ = false;
        dirty = true;
        return;
    }
    float ox = zoom_x_, oy = zoom_y_, os = zoom_scale_;
    if (in.touch_down && hit(ZOOM_CLOSE, in.tx, in.ty)) {
        zoom_open_ = false;
        dirty = true;
        return;
    }
    // change scale around the centre of the view
    auto rescale = [&](float ns) {
        float cx = zoom_x_ + 160 / zoom_scale_, cy = zoom_y_ + (240 - ZOOM_TOP) / 2 / zoom_scale_;
        zoom_scale_ = ns;
        zoom_x_ = cx - 160 / ns;
        zoom_y_ = cy - (240 - ZOOM_TOP) / 2 / ns;
    };
    if (in.touch_down && in.ty < ZOOM_TOP) {
        for (int i = 0; i < (int)std::size(ZOOMS); i++)
            if (hit(zoom_button(i), in.tx, in.ty)) rescale(ZOOMS[i].scale);
    } else if (in.touching && in.ty >= ZOOM_TOP) {
        // drag: the card follows the stylus
        if (zoom_pen_x_ >= 0 && !in.touch_down) {
            zoom_x_ -= (in.tx - zoom_pen_x_) / zoom_scale_;
            zoom_y_ -= (in.ty - zoom_pen_y_) / zoom_scale_;
        }
        zoom_pen_x_ = in.tx;
        zoom_pen_y_ = in.ty;
    }
    if (!in.touching) zoom_pen_x_ = zoom_pen_y_ = -1;
    float step = 6 / zoom_scale_;
    if (in.held & K_LEFT) zoom_x_ -= step;
    if (in.held & K_RIGHT) zoom_x_ += step;
    if (in.held & K_UP) zoom_y_ -= step;
    if (in.held & K_DOWN) zoom_y_ += step;
    zoom_y_ += in.scroll / zoom_scale_;
    zoom_x_ += in.scroll_x / zoom_scale_;
    clamp_zoom();
    if (zoom_x_ != ox || zoom_y_ != oy || zoom_scale_ != os) {
        zoom_dirty_ = true;
        dirty = true;
    }
}

void App::draw_zoom() {
    const Theme& t = theme(settings_.night);
    bottom.resize(320, 240, t.bg);
    if (zoom_dirty_) {
        try {
            view_->draw_zoomed(zoom_, zoom_scale_, zoom_x_, zoom_y_);
        } catch (const std::bad_alloc&) {
            free_for_card();
            view_->draw_zoomed(zoom_, zoom_scale_, zoom_x_, zoom_y_);
        }
        zoom_dirty_ = false;
    }
    for (int y = 0; y < zoom_.height() && ZOOM_TOP + y < 240; y++)
        std::copy(zoom_.data() + (size_t)y * 320, zoom_.data() + (size_t)y * 320 + 320,
                  bottom.data() + (size_t)(ZOOM_TOP + y) * 320);
    bottom.fill_rect(0, ZOOM_TOP - 1, 320, 1, t.border);
    for (int i = 0; i < (int)std::size(ZOOMS); i++)
        button(bottom, fonts_, {zoom_button(i), ZOOMS[i].label, "", "", zoom_scale_ == ZOOMS[i].scale ? 0u : t.hard},
               settings_.night);
    button(bottom, fonts_, {ZOOM_CLOSE, "Close", "", ""}, settings_.night);
}


void App::card_action(CardAction op, int flag) {
    if (!card_) return;
    std::string err;
    if (!eng()->card_action(op, flag, *card_, err)) {
        show_message("Couldn't change the card", err, Mode::Review);
        return;
    }
    can_undo_ = true;
    menu_open_ = false;
    dirty = true;
    switch (op) {
        case CardAction::BuryCard:
        case CardAction::BuryNote:
        case CardAction::SuspendCard:
        case CardAction::SuspendNote:
            status_ = op == CardAction::BuryCard      ? "Buried the card"
                      : op == CardAction::BuryNote    ? "Buried the note"
                      : op == CardAction::SuspendCard ? "Suspended the card"
                                                      : "Suspended the note";
            cancel_prefetch();
            next_card();
            card_note_ = status_ + " (SELECT to undo)";
            break;
        case CardAction::SetFlag:
            card_note_ = flag ? std::string("Flagged ") + FLAGS[flag - 1].name : "Flag removed";
            break;
        case CardAction::ToggleMark:
            card_marked_ = card_->marked;
            card_note_ = card_marked_ ? "Marked" : "Unmarked";
            break;
    }
}

std::string App::action_for(const std::string& button) const {
    auto nt = settings_.nt_buttons.find(std::to_string(current_mid_));
    if (nt != settings_.nt_buttons.end()) {
        auto it = nt->second.find(button);
        if (it != nt->second.end()) return it->second;
    }
    auto it = settings_.buttons.find(button);
    if (it != settings_.buttons.end()) return it->second;
    auto d = default_buttons().find(button);
    return d != default_buttons().end() ? d->second : "none";
}

void App::run_action(const std::string& a) {
    using Op = CardAction;
    if (a == "again" || a == "hard" || a == "good" || a == "easy") {
        // like A: the first press shows the answer, the next one rates
        if (!answer_shown_) show_answer();
        else answer(a == "again" ? Rating::Again : a == "hard" ? Rating::Hard : a == "good" ? Rating::Good : Rating::Easy);
    } else if (a == "page_up" || a == "page_down") {
        scroll_ = std::clamp(scroll_ + (a == "page_up" ? -200 : 200), 0, max_scroll());
        dirty = true;
    } else if (a == "extra") {
        if (!answer_shown_) return;  // extra sections belong to the answer side
        reveal_now_ = !reveal_now_;
        int keep = scroll_;
        render_current();
        scroll_ = std::min(keep, max_scroll());
    } else if (a == "zoom") {
        open_zoom();
    } else if (a == "undo") {
        cancel_prefetch();
        undo();
    } else if (a == "menu") {
        menu_open_ = true;
        dirty = true;
    } else if (a == "scratchpad") {
        settings_.scratchpad = !settings_.scratchpad;
        settings_.save(settings_path_);
        clear_scratch();
        dirty = true;
    } else if (a == "bury") {
        card_action(Op::BuryCard);
    } else if (a == "bury_note") {
        card_action(Op::BuryNote);
    } else if (a == "suspend") {
        card_action(Op::SuspendCard);
    } else if (a == "suspend_note") {
        card_action(Op::SuspendNote);
    } else if (a == "mark") {
        card_action(Op::ToggleMark);
    } else if (a.rfind("flag:", 0) == 0) {
        int f = a[5] - '0';
        card_action(Op::SetFlag, card_ && (card_->flags & 7) == f ? 0 : f);  // pressing again removes it
    } else if (a.rfind("key:", 0) == 0 && script_) {
        // the card's script may change shared storage, so the prepared next card is redone
        cancel_prefetch();
        if (answer_shown_) prefetch_due_ = true;
        // The card's own buttons (Malleus: N for the next resource) take over from ZR's
        // "show all", which would otherwise keep every section open and hide what they do
        bool was_revealed = answer_shown_ && reveal_now_;
        reveal_now_ = false;
        bool changed = script_->key(a.substr(4)) || was_revealed;
        bool flip = script_->take_answer_request() && !answer_shown_;  // e.g. Malleus, once all are revealed
        if (flip) {
            show_answer();
        } else if (changed) {
            current_html_ = script_->html();
            int keep = scroll_;
            render_current();
            scroll_ = std::min(keep, max_scroll());
        }
    }
}

// e.g. "ZL N   ◀▶ ←/→   ZR extra sections"
std::string App::button_hints() const {
    std::string out;
    std::string l = action_for("LEFT"), r = action_for("RIGHT");
    auto add = [&](const std::string& s) { out += (out.empty() ? "" : "  ·  ") + s; };
    auto quiet = [](const std::string& a) {  // shown on the rating buttons, or obvious
        return a == "none" || a == "again" || a == "hard" || a == "good" || a == "easy" || a == "scroll_up" ||
               a == "scroll_down";
    };
    if (quiet(l)) l = "none";
    if (quiet(r)) r = "none";
    for (const char* b : {"L", "R", "ZL", "ZR"}) {
        std::string a = action_for(b);
        if (quiet(a)) continue;
        if (std::string(b) == "L" && a == "page_up" && action_for("R") == "page_down") {
            add("L/R page");
            continue;
        }
        if (std::string(b) == "R" && a == "page_down" && action_for("L") == "page_up") continue;
        add(std::string(b) + " " + action_short_label(a) + (settings_.ring_button == b ? "/ring" : ""));
    }
    if (l != "none" || r != "none") {
        if (l.rfind("key:", 0) == 0 && r.rfind("key:", 0) == 0)
            add("◀▶ " + action_short_label(l) + "/" + action_short_label(r));
        else {
            if (l != "none") add("◀ " + action_short_label(l));
            if (r != "none") add("▶ " + action_short_label(r));
        }
    }
    return out;
}

// Which layout the shared set matches, or -1 for a custom one.
int App::current_preset() const {
    const auto& p = button_presets();
    for (int i = 0; i < (int)p.size(); i++) {
        if (settings_.ring_button != p[i].ring_button) continue;
        bool same = true;
        for (auto& b : assignable_buttons()) {
            auto it = settings_.buttons.find(b.id);
            const std::string& cur = it != settings_.buttons.end() ? it->second : default_buttons().at(b.id);
            if (cur != p[i].buttons.at(b.id)) same = false;
        }
        if (same) return i;
    }
    return -1;
}

// Sets the ring button and the shared set. A note type's own set changes too
// where it still had the shared value, so a copy made earlier doesn't keep ◀ ▶
// sending arrow keys after choosing Left hand; its own choices stay.
void App::apply_preset(const Preset& p) {
    for (auto& b : assignable_buttons()) {
        auto it = settings_.buttons.find(b.id);
        std::string old = it != settings_.buttons.end() ? it->second : default_buttons().at(b.id);
        const std::string& now = p.buttons.at(b.id);
        for (auto& nt : settings_.nt_buttons) {
            auto o = nt.second.find(b.id);
            if (o != nt.second.end() && o->second == old) o->second = now;
        }
        settings_.buttons[b.id] = now;
    }
    settings_.ring_button = p.ring_button;
}

void App::open_buttons(int64_t mid, Mode ret) {
    btn_mid_ = mid;
    btn_return_ = ret;
    btn_sel_ = 0;
    btn_scroll_ = 0;
    menu_open_ = false;
    mode_ = Mode::Buttons;
    dirty = true;
}

void App::on_buttons(const Input& in) {
    const auto& btns = assignable_buttons();
    std::string key = std::to_string(btn_mid_);
    bool own = btn_mid_ && settings_.nt_buttons.count(key);
    // rows: [layout, which button opens the ring (shared set only)], the buttons and ring slots, [back to the shared set]
    int first = btn_mid_ ? 0 : 2;
    int rows = first + (int)btns.size() + (btn_mid_ ? 1 : 0);
    if (in.down & K_DOWN) btn_sel_ = (btn_sel_ + 1) % rows;
    if (in.down & K_UP) btn_sel_ = (btn_sel_ + rows - 1) % rows;
    if (in.down & (K_DOWN | K_UP)) dirty = true;
    if (in.down & (K_B | K_START | K_SELECT)) {
        settings_.save(settings_path_);
        mode_ = btn_return_;
        dirty = true;
        return;
    }
    int delta = (in.down & K_RIGHT) ? 1 : (in.down & K_LEFT) ? -1 : (in.down & K_R) ? 10 : (in.down & K_L) ? -10 : 0;
    if (!btn_mid_ && btn_sel_ == 0) {
        if (!delta) return;
        const auto& p = button_presets();
        int n = (int)p.size(), cur = current_preset();
        // from "Custom", ▶ goes to the first layout and ◀ to the last
        int i = cur < 0 ? (delta > 0 ? 0 : n - 1) : ((cur + (delta > 0 ? 1 : -1)) % n + n) % n;
        apply_preset(p[i]);
        settings_.save(settings_path_);
        return;
    }
    if (!btn_mid_ && btn_sel_ == 1) {
        if (!delta) return;
        const auto& c = ring_button_choices();
        int i = 0;
        for (int j = 0; j < (int)c.size(); j++)
            if (c[j] == settings_.ring_button) i = j;
        int n = (int)c.size();
        settings_.ring_button = c[((i + (delta > 0 ? 1 : -1)) % n + n) % n];
        settings_.save(settings_path_);
        return;
    }
    if (btn_sel_ == first + (int)btns.size()) {
        if ((in.down & K_A) && own) {
            settings_.nt_buttons.erase(key);
            settings_.save(settings_path_);
        }
        return;
    }
    if (!delta) return;
    const auto& acts = button_actions();
    const char* id = btns[btn_sel_ - first].id;
    ButtonMap& target = btn_mid_ ? settings_.nt_buttons[key] : settings_.buttons;
    if (btn_mid_ && !own) {
        // start this note type's set from the shared one
        for (auto& b : btns) {
            auto it = settings_.buttons.find(b.id);
            target[b.id] = it != settings_.buttons.end() ? it->second : default_buttons().at(b.id);
        }
    }
    std::string cur = target.count(id) ? target[id] : default_buttons().at(id);
    int i = 0;
    for (int j = 0; j < (int)acts.size(); j++)
        if (acts[j] == cur) i = j;
    int n = (int)acts.size();
    target[id] = acts[((i + delta) % n + n) % n];
    settings_.save(settings_path_);
}

void App::draw_buttons() {
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    std::string key = std::to_string(btn_mid_);
    bool own = btn_mid_ && settings_.nt_buttons.count(key);
    std::string scope = !btn_mid_ ? "All note types" : fit(fonts_, current_nt_name_, 13, 240);
    draw_header(top, "Buttons", scope);
    const auto& btns = assignable_buttons();
    auto effective = [&](const char* id) {
        if (btn_mid_ && own) {
            auto& m = settings_.nt_buttons.at(key);
            if (m.count(id)) return m.at(id);
        }
        auto it = settings_.buttons.find(id);
        return it != settings_.buttons.end() ? it->second : default_buttons().at(id);
    };
    int first = btn_mid_ ? 0 : 2;
    int rows = first + (int)btns.size() + (btn_mid_ ? 1 : 0);
    const int visible = 7, row_h = 28;
    if (btn_sel_ < btn_scroll_) btn_scroll_ = btn_sel_;
    if (btn_sel_ >= btn_scroll_ + visible) btn_scroll_ = btn_sel_ - visible + 1;
    float hl = 34 + glide(btn_glide_, (float)btn_sel_ * row_h, row_h * visible) - btn_scroll_ * row_h;
    top.push_clip({0, 34, 400, row_h * visible});
    top.fill_round_rect(14, (int)std::lround(hl), 372, 26, 6, t.accent);
    top.pop_clip();
    for (int r = btn_scroll_; r < rows && r < btn_scroll_ + visible; r++) {
        int y = 34 + (r - btn_scroll_) * row_h;
        bool sel = std::fabs(y - hl) < row_h / 2.0f;
        uint32_t tc = sel ? t.accent_text : t.text;
        if (!btn_mid_ && r == 0) {
            int p = current_preset();
            text(top, fonts_, 26, (float)y + 5, "Layout", 15, tc, FACE_SANS_BOLD);
            std::string v = std::string("‹ ") + (p < 0 ? "Custom" : button_presets()[p].label) + " ›";
            text(top, fonts_, 374 - text_w(fonts_, v, 14), (float)y + 5, v, 14, tc);
            continue;
        }
        if (!btn_mid_ && r == 1) {
            text(top, fonts_, 26, (float)y + 5, "Hold for the ring", 15, tc, FACE_SANS_BOLD);
            std::string v = "‹ " + (settings_.ring_button == "none" ? std::string("Off") : settings_.ring_button) + " ›";
            text(top, fonts_, 374 - text_w(fonts_, v, 14), (float)y + 5, v, 14, tc);
            continue;
        }
        if (r == first + (int)btns.size()) {
            std::string label = own ? "Use the set for all note types (A)" : "Using the set for all note types";
            text(top, fonts_, 26, (float)y + 5, label, 14, sel ? t.accent_text : t.dim);
            continue;
        }
        const auto& b = btns[r - first];
        text(top, fonts_, 26, (float)y + 5, b.label, 15, tc, FACE_SANS_BOLD);
        std::string v = "‹ " + action_label(effective(b.id)) + " ›";
        text(top, fonts_, 374 - text_w(fonts_, v, 14), (float)y + 5, v, 14, tc);
    }
    if (rows > visible) {
        int bar_h = row_h * visible * visible / rows;
        int bar_y = 34 + (row_h * visible - bar_h) * btn_scroll_ / std::max(1, rows - visible);
        top.fill_round_rect(389, bar_y, 3, bar_h, 1, t.border);
    }
    bottom.resize(320, 240, t.bg);
    std::string help =
        !btn_mid_ && btn_sel_ == 0
            ? "Standard: A B X Y rate, the ring is on ZR. One-handed on the right, hold ZR and use the C-stick for "
              "the ring. Left hand: ▶ Good, ▼ Again, ▲ Easy, ◀ Hard (the first press shows the answer), the ring "
              "is on ZL and L shows the extra sections. A B X Y always rate, and any button can be changed after."
        : !btn_mid_
            ? "What these buttons do while reviewing. ◀ ▶ change, L/R jump 10. The ring: hold its button, push "
              "the circle pad or C-stick towards an action and let go (a quick tap still does the button's own "
              "job). \"Card key\" sends that key to the card, for decks with their own shortcuts (Malleus: N "
              "reveals the next cloze). Each note type can have its own set: More > Buttons while reviewing."
                  : own ? "These apply only to this note type. Changing one here doesn't affect other decks."
                        : "Change any button to give this note type its own set, starting from the set for all note "
                          "types.";
    paragraph(bottom, fonts_, 14, 14, 292, help, 13, t.dim);
    text(bottom, fonts_, 14, 216, "B: back", 12, t.dim);
}

void App::on_menu(const Input& in) {
    using Op = CardAction;
    if (in.down & (K_B | K_START)) {
        menu_open_ = false;
        dirty = true;
        return;
    }
    if (!in.touch_down) return;
    int x = in.tx, y = in.ty;
    if (hit({8, 8, 148, 40}, x, y)) card_action(Op::BuryCard);
    else if (hit({164, 8, 148, 40}, x, y)) card_action(Op::BuryNote);
    else if (hit({8, 54, 148, 40}, x, y)) card_action(Op::SuspendCard);
    else if (hit({164, 54, 148, 40}, x, y)) card_action(Op::SuspendNote);
    else if (y >= 104 && y < 140) {
        int i = (x - 8) / 38;  // 0 = no flag, 1-7 flags
        if (i >= 0 && i <= 7) card_action(Op::SetFlag, i);
    } else if (hit({8, 146, 148, 40}, x, y)) card_action(Op::ToggleMark);
    else if (hit({164, 146, 148, 40}, x, y)) {
        settings_.scratchpad = !settings_.scratchpad;
        settings_.save(settings_path_);
        clear_scratch();
        menu_open_ = false;
        dirty = true;
    } else if (hit({8, 194, 96, 40}, x, y)) {
        open_zoom();
    } else if (hit({112, 194, 96, 40}, x, y)) {
        open_buttons(current_mid_, Mode::Review);
    } else if (hit({216, 194, 96, 40}, x, y)) {
        menu_open_ = false;
        dirty = true;
    }
}

void App::draw_menu() {
    const Theme& t = theme(settings_.night);
    bottom.resize(320, 240, t.bg);
    button(bottom, fonts_, {{8, 8, 148, 40}, "Bury card", "", "", t.hard}, settings_.night);
    button(bottom, fonts_, {{164, 8, 148, 40}, "Bury note", "", "", t.hard}, settings_.night);
    button(bottom, fonts_, {{8, 54, 148, 40}, "Suspend card", "", "", t.again}, settings_.night);
    button(bottom, fonts_, {{164, 54, 148, 40}, "Suspend note", "", "", t.again}, settings_.night);
    int current = card_ ? (card_->flags & 7) : 0;
    for (int i = 0; i <= 7; i++) {
        Rect r{8 + i * 38, 104, 34, 34};
        if (i == current) bottom.fill_round_rect(r.x - 2, r.y - 2, r.w + 4, r.h + 4, 9, t.text);
        if (i == 0) {
            bottom.fill_round_rect(r.x, r.y, r.w, r.h, 7, t.panel);
            text_centered(bottom, fonts_, r, "none", 11, t.dim);
        } else {
            bottom.fill_round_rect(r.x, r.y, r.w, r.h, 7, rgba(FLAGS[i - 1].r, FLAGS[i - 1].g, FLAGS[i - 1].b));
        }
    }
    button(bottom, fonts_, {{8, 146, 148, 40}, card_marked_ ? "Unmark note" : "Mark note", "", ""}, settings_.night);
    button(bottom, fonts_, {{164, 146, 148, 40}, settings_.scratchpad ? "Scratchpad off" : "Scratchpad on", "", ""},
           settings_.night);
    button(bottom, fonts_, {{8, 194, 96, 40}, "Zoom", "", ""}, settings_.night);
    button(bottom, fonts_, {{112, 194, 96, 40}, "Buttons…", "", ""}, settings_.night);
    button(bottom, fonts_, {{216, 194, 96, 40}, "Close", "", "", t.hard}, settings_.night);
}

// ---------------------------------------------------------------- the ring

uint32_t App::ring_key() const {
    for (auto& b : assignable_buttons())
        if (b.key && settings_.ring_button == b.id) return b.key;
    return 0;
}

static const int RING_HOLD_MS = 170;  // longer is a hold, shorter a tap
static const int RING_GROW_MS = 80;

// Hold the ring button: after about a sixth of a second the ring of eight actions
// appears on the bottom screen; push the circle pad or C-stick towards one and let go of
// the button to do it (let go with the pad centred to cancel). A short tap
// does the button's usual action.
bool App::on_ring(const Input& in) {
    uint32_t key = ring_key();
    if (!key) return false;
    if (in.down & key) {
        ring_pending_ = true;
        ring_press_ms_ = pf_.local_clock_ms();
        ring_frames_ = 0;
        ring_sel_ = -1;
    }
    if (!ring_pending_) return false;
    if (in.held & key) {
        ring_frames_++;
        if (!ring_open_ && (pf_.local_clock_ms() - ring_press_ms_ >= RING_HOLD_MS || ring_frames_ >= 10)) {
            ring_open_ = true;
            ring_open_ms_ = pf_.local_clock_ms();
            dirty = true;
        }
        if (!ring_open_) return false;  // still could be a tap: other buttons work meanwhile
        if (pf_.local_clock_ms() - ring_open_ms_ < RING_GROW_MS) dirty = true;  // growing in
        if (std::abs(in.stick_x - ring_stick_x_) > 6 || std::abs(in.stick_y - ring_stick_y_) > 6) {
            ring_stick_x_ = in.stick_x;
            ring_stick_y_ = in.stick_y;
            dirty = true;
        }
        int sel = -1;
        int dx = in.stick_x, dy = in.stick_y;
        if (dx * dx + dy * dy > 60 * 60) {
            // 0 = up, clockwise in eighths
            double a = std::atan2((double)dx, (double)dy);  // 0 up, +pi/2 right
            sel = ((int)std::lround(a / (M_PI / 4)) + 8) % 8;
        }
        if (sel != ring_sel_) {
            ring_sel_ = sel;
            dirty = true;
        }
        return true;  // the ring has the controls
    }
    // let go
    ring_pending_ = false;
    if (ring_open_) {
        ring_open_ = false;
        dirty = true;
        int sel = ring_sel_;
        ring_sel_ = -1;
        if (sel >= 0) run_action(action_for(RING_IDS[sel]));
        return true;
    }
    for (auto& b : assignable_buttons())
        if (b.key == key) run_action(action_for(b.id));  // a tap
    return true;
}

// The icon a ring slot shows: a bundled emoji image, or "" (then drawn: flags, keys).
static const char* ring_icon(const std::string& a) {
    if (a == "suspend" || a == "suspend_note") return "23f8.png";  // ⏸️
    if (a == "bury" || a == "bury_note") return "1f4a4.png";       // 💤
    if (a == "mark") return "2b50.png";                             // ⭐
    if (a == "undo") return "21a9.png";                             // ↩️
    if (a == "scratchpad") return "270f.png";                       // ✏️
    if (a == "extra") return "1f4d6.png";                           // 📖
    if (a == "zoom") return "1f50d.png";                            // 🔍
    if (a == "menu") return "1f4cb.png";                            // 📋
    if (a == "page_up") return "23eb.png";                          // ⏫
    if (a == "page_down") return "23ec.png";                        // ⏬
    return "";
}

// A ring of eight wedges on the bottom screen, over the dimmed review: each
// shows its action's icon; the one the circle pad points at lights up and
// moves out a little, and its name is in the middle. It grows in over
// RING_GROW_MS when it opens (straight away with Animations off).
void App::draw_ring() {
    const Theme& t = theme(settings_.night);
    float grow = settings_.animations
                     ? std::clamp((pf_.local_clock_ms() - ring_open_ms_ + 16) / (float)RING_GROW_MS, 0.0f, 1.0f)
                     : 1.0f;
    float ease = 1 - (1 - grow) * (1 - grow) * (1 - grow);  // fast, then settling
    // dim what's behind
    uint8_t dim = (uint8_t)(170 * ease);
    {
        uint32_t keep = 256 - dim;  // darken in place: a multiply per pixel, not a blend
        uint32_t* px = bottom.data();
        for (int i = 0; i < 320 * 240; i++) {
            uint32_t p = px[i];
            px[i] = (p & 0xFF000000u) | ((((p & 0xFF00FF) * keep) >> 8) & 0xFF00FF) | ((((p & 0xFF00) * keep) >> 8) & 0xFF00);
        }
    }
    const float cx = 160, cy = 122;
    const float r_in = 40 * (0.7f + 0.3f * ease), r_out = 100 * (0.7f + 0.3f * ease), pop = 7;
    const float eighth = (float)M_PI / 4;
    uint32_t wedge = settings_.night ? rgba(58, 58, 62) : rgba(248, 248, 250);
    uint32_t edge = settings_.night ? rgba(90, 90, 96) : rgba(205, 205, 212);
    uint8_t alpha = (uint8_t)(255 * ease);
    // wedges, anti-aliased, with a small gap between them
    for (int y = (int)(cy - r_out - pop - 2); y <= (int)(cy + r_out + pop + 2); y++) {
        if (y < 0 || y >= 240) continue;
        for (int x = (int)(cx - r_out - pop - 2); x <= (int)(cx + r_out + pop + 2); x++) {
            if (x < 0 || x >= 320) continue;
            float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            float d = std::sqrt(dx * dx + dy * dy);
            if (d < r_in - 1 || d > r_out + pop + 1) continue;
            float ang = std::atan2(dx, -dy);  // 0 up, clockwise
            if (ang < 0) ang += 2 * (float)M_PI;
            // turned by half a wedge, so the top wedge (both sides of 0°) is one span
            float turned = std::fmod(ang + eighth / 2, 2 * (float)M_PI);
            int sector = std::min(7, (int)std::floor(turned / eighth));
            bool sel = sector == ring_sel_;
            float outer = r_out + (sel ? pop * ease : 0);
            float inner = r_in + (sel ? pop * ease * 0.4f : 0);
            float radial = std::min(std::min(d - inner, outer - d) + 0.5f, 1.0f);
            if (radial <= 0) continue;
            // distance (in pixels along the arc) to the nearest wedge boundary
            float off = turned - sector * eighth;
            float to_edge = std::min(off, eighth - off) * d;
            float gap = std::min(to_edge - 1.5f, 1.0f);
            if (gap <= 0) continue;
            float cov = std::max(0.0f, std::min(radial, gap));
            bool rim = std::min(d - inner, outer - d) < 1.2f || to_edge < 2.7f;
            uint32_t c = sel ? t.accent : rim ? edge : wedge;
            bottom.blend(x, y, c, (uint8_t)(cov * alpha));
        }
    }
    // icons
    for (int i = 0; i < 8; i++) {
        std::string act = action_for(RING_IDS[i]);
        bool sel = i == ring_sel_;
        float mid = (r_in + r_out) / 2 + (sel ? pop * ease * 0.7f : 0);
        float a = i * eighth;
        int ix = (int)std::lround(cx + std::sin(a) * mid), iy = (int)std::lround(cy - std::cos(a) * mid);
        int size = (int)((sel ? 30 : 26) * ease);
        if (size < 4) continue;
        const char* icon = ring_icon(act);
        if (*icon) {
            std::string fonts = pf_.fonts_dir();
            if (auto img = load_media_image(fonts.substr(0, fonts.rfind('/')) + "/emoji", icon))
                bottom.draw_image(*img, ix - size / 2, iy - size / 2, size, size);
        } else if (act.rfind("flag:", 0) == 0) {
            // a pennant in the flag's colour (a struck-through grey one: no flag)
            int f = act[5] - '0';
            uint32_t fc = f >= 1 && f <= 7 ? rgba(FLAGS[f - 1].r, FLAGS[f - 1].g, FLAGS[f - 1].b) : t.dim;
            int h = size, w = size * 3 / 4, x0 = ix - w / 2, y0 = iy - h / 2;
            bottom.fill_rect(x0, y0, 2, h, sel ? t.accent_text : t.text);
            for (int yy = 0; yy < h * 3 / 5; yy++) {
                int len = (int)((w - 2) * (1 - std::abs(yy - h * 0.3f) / (h * 0.3f)));
                bottom.fill_rect(x0 + 2, y0 + yy, std::max(1, len), 1, fc);
            }
            if (!f) bottom.fill_rect(x0 - 2, iy, w + 4, 2, sel ? t.accent_text : t.text);
        } else if (act != "none") {
            // a keycap with the key's name
            std::string k = action_short_label(act);
            int w = std::max(size, (int)text_w(fonts_, k, 12) + 10), h = size * 4 / 5;
            bottom.fill_round_rect(ix - w / 2, iy - h / 2, w, h, 5, sel ? t.accent_text : t.border);
            bottom.fill_round_rect(ix - w / 2 + 1, iy - h / 2 + 1, w - 2, h - 3, 4, sel ? t.accent : wedge);
            text_centered(bottom, fonts_, {ix - w / 2, iy - 8, w, 14}, k, 12, sel ? t.accent_text : t.text,
                          FACE_SANS_BOLD);
        }
    }
    // the middle: what letting go will do, and where the pad points
    float hub = r_in - 4;
    bottom.fill_circle((int)cx, (int)cy, (int)hub, settings_.night ? rgba(40, 40, 44) : rgba(255, 255, 255));
    if (ring_sel_ >= 0) {
        std::string name = action_label(action_for(RING_IDS[ring_sel_]));
        auto lines = wrap(fonts_, name, 11, (int)(hub * 2 - 8));
        float y = cy - lines.size() * 7.0f;
        for (auto& l : lines) {
            text_centered(bottom, fonts_, {(int)(cx - hub), (int)y, (int)(hub * 2), 14}, l, 11, t.text,
                          FACE_SANS_BOLD);
            y += 14;
        }
    } else {
        text_centered(bottom, fonts_, {(int)(cx - hub), (int)cy - 14, (int)(hub * 2), 14}, "push to", 11, t.dim);
        text_centered(bottom, fonts_, {(int)(cx - hub), (int)cy, (int)(hub * 2), 14}, "choose", 11, t.dim);
    }
    // the circle pad's position, as a dot inside the hub
    float px = ring_stick_x_ / 156.0f, py = -ring_stick_y_ / 156.0f;
    float len = std::sqrt(px * px + py * py);
    if (len > 1) px /= len, py /= len;
    if (len > 0.15f)
        bottom.fill_circle((int)(cx + px * (hub - 6)), (int)(cy + py * (hub - 6)), 3, t.accent);
    const char* hint = ring_sel_ >= 0 ? "let go to do it  ·  centre to cancel" : "let go to cancel";
    text_centered(bottom, fonts_, {0, 3, 320, 14}, hint, 11, rgba(235, 235, 235));
}

void App::on_review(const Input& in) {
    if (loading_card_ && !(in.down & (K_START | K_SELECT))) return;
    if (zoom_open_) {
        on_zoom(in);
        return;
    }
    if (menu_open_) {
        on_menu(in);
        return;
    }
    if (in.touch_down && !settings_.scratchpad && hit(ZOOM_BTN, in.tx, in.ty)) {
        open_zoom();
        return;
    }
    if (in.touch_down && hit(MORE_BTN, in.tx, in.ty)) {
        menu_open_ = true;
        dirty = true;
        return;
    }
    if (settings_.scratchpad) {
        if (in.touch_down && hit(CLEAR_BTN, in.tx, in.ty)) {
            clear_scratch();
            dirty = true;
            return;
        }
        if (in.touching && in.ty >= 40) {
            uint32_t ink = settings_.night ? rgba(235, 235, 235) : rgba(30, 30, 30);
            if (pen_x_ < 0 || in.touch_down) {
                pen_x_ = in.tx;
                pen_y_ = in.ty;
            }
            int dx = in.tx - pen_x_, dy = in.ty - pen_y_;
            int steps = std::max(1, std::max(std::abs(dx), std::abs(dy)));
            for (int i = 0; i <= steps; i++)
                scratch_.fill_circle(pen_x_ + dx * i / steps, pen_y_ + dy * i / steps, 1, ink);
            pen_x_ = in.tx;
            pen_y_ = in.ty;
            dirty = true;
        } else if (!in.touching) {
            pen_x_ = pen_y_ = -1;
        }
    }
    if (on_ring(in)) return;
    // scrolling (not while the ring is open: the circle pad is choosing)
    int step = 0;
    for (auto& b : assignable_buttons())
        if (b.key && (in.held & b.key) && b.key != ring_key()) {
            std::string a = action_for(b.id);
            if (a == "scroll_down") step += 6;
            else if (a == "scroll_up") step -= 6;
        }
    if (!ring_open_) step += in.scroll;
    if (step) {
        int ns = std::clamp(scroll_ + step, 0, max_scroll());
        if (ns != scroll_) {
            scroll_ = ns;
            dirty = true;
        }
    }
    if (in.down & K_START) {
        loading_card_ = pending_reveal_ = false;
        pending_rating_ = -1;
        cancel_prefetch();
        flush_timing(pf_.data_dir());
        build_rows();
        mode_ = Mode::Decks;
        {
            Engine* e = eng();
            worker_.submit([e] { e->checkpoint(); });
        }
        sync_after_studying();
        return;
    }
    if (in.down & K_SELECT) {
        cancel_prefetch();
        undo();
        return;
    }
    Rect reveal_r{10, 112, 300, 34};
    if (answer_shown_ && has_extra_ && in.touch_down && !settings_.scratchpad && hit(reveal_r, in.tx, in.ty)) {
        run_action("extra");
        return;
    }
    // L, R, ZL, ZR, ◀, ▶: whatever they're assigned to (Settings > Buttons);
    // the ring button's own action runs on a short tap (on_ring)
    uint32_t ring = ring_key();
    for (auto& b : assignable_buttons())
        if ((in.down & b.key) && b.key != ring) {
            run_action(action_for(b.id));
            return;
        }
    auto buttons = review_buttons();
    int touched = -1;
    if (in.touch_down && !settings_.scratchpad)
        for (size_t i = 0; i < buttons.size(); i++)
            if (hit(buttons[i].r, in.tx, in.ty)) touched = (int)i;
    if (!answer_shown_) {
        if ((in.down & K_A) || touched == 0) show_answer();
        return;
    }
    if ((in.down & K_B) || touched == 0) answer(Rating::Again);
    else if ((in.down & K_Y) || touched == 1) answer(Rating::Hard);
    else if ((in.down & K_A) || touched == 2) answer(Rating::Good);
    else if ((in.down & K_X) || touched == 3) answer(Rating::Easy);
}

void App::draw_review() {
    const Theme& t = theme(settings_.night);
    if (loading_card_) {  // the card is being prepared in the background
        top.resize(400, 240, t.bg);
        text_centered(top, fonts_, {0, 104, 400, 24}, "Preparing the card…", 16, t.dim);
        bottom.resize(320, 240, t.bg);
        text_centered(bottom, fonts_, {0, 100, 320, 20}, "Loading its images", 13, t.dim);
        text(bottom, fonts_, 12, 216, "START: decks", 12, t.dim);
        return;
    }
    const Canvas& cv = view_->canvas();
    top.resize(400, 240, t.bg);
    for (int y = 0; y < 240 && y + scroll_ < cv.height(); y++)
        std::copy(cv.data() + (size_t)(y + scroll_) * cv.width(), cv.data() + (size_t)(y + scroll_) * cv.width() + 400,
                  top.data() + (size_t)y * 400);
    if (cv.height() > 240) {
        int bar_h = std::max(12, 240 * 240 / cv.height());
        int bar_y = (240 - bar_h) * scroll_ / std::max(1, max_scroll());
        top.fill_round_rect(395, bar_y, 4, bar_h, 2, rgba(0, 0, 0, 90));
    }
    if (pending_reveal_ || pending_rating_ >= 0) {  // a press waiting on the background
        const char* what = pending_reveal_ ? "Preparing the answer…" : "Saving…";
        int w = (int)text_w(fonts_, what, 12) + 16;
        top.fill_round_rect(400 - w - 6, 216, w, 20, 8, rgba(0, 0, 0, 160));
        text(top, fonts_, (float)(400 - w - 6 + 8), 219, what, 12, rgba(255, 255, 255));
    }
    if (zoom_open_) {
        // outline the magnified area on the top screen
        int bx = (int)zoom_x_, by = (int)zoom_y_ - scroll_;
        int bw = (int)(320 / zoom_scale_), bh = (int)((240 - ZOOM_TOP) / zoom_scale_);
        uint32_t c = t.accent;
        top.fill_rect(bx, by, bw, 2, c);
        top.fill_rect(bx, by + bh - 2, bw, 2, c);
        top.fill_rect(bx, by, 2, bh, c);
        top.fill_rect(bx + bw - 2, by, 2, bh, c);
        draw_zoom();
        return;
    }
    if (menu_open_) {
        draw_menu();
        return;
    }
    bottom.resize(320, 240, t.bg);
    if (settings_.scratchpad) std::copy(scratch_.data(), scratch_.data() + 320 * 240, bottom.data());
    {
        DeckCounts c = counts_;
        std::string kind = card_ ? card_->kind : "";
        auto chip = [&](float x, uint32_t v, uint32_t col, bool current) {
            std::string s = std::to_string(v);
            float w = text_w(fonts_, s, 16, FACE_SANS_BOLD);
            if (current) bottom.fill_rect((int)x, 34, (int)w, 2, col);
            text(bottom, fonts_, x, 12, s, 16, col, FACE_SANS_BOLD);
            return x + w + 14;
        };
        float x = 12;
        x = chip(x, c.new_count, t.new_c, kind == "new");
        x = chip(x, c.learn_count, t.learn_c, kind == "learn" || kind == "daylearn");
        x = chip(x, c.review_count, t.review_c, kind == "review");
        // flag and mark on the current card
        if (card_ && (card_->flags & 7)) {
            auto& f = FLAGS[(card_->flags & 7) - 1];
            bottom.fill_circle((int)x + 4, 21, 6, rgba(f.r, f.g, f.b));
            x += 18;
        }
        if (card_marked_) text(bottom, fonts_, x, 14, "★", 14, t.learn_c, FACE_SANS_BOLD);
    }
    button(bottom, fonts_, {MORE_BTN, "More", "", ""}, settings_.night);
    if (!settings_.scratchpad) button(bottom, fonts_, {ZOOM_BTN, "Zoom", "", "", t.hard}, settings_.night);
    if (settings_.scratchpad) {
        button(bottom, fonts_, {CLEAR_BTN, "Clear", "", ""}, settings_.night);
        bottom.fill_rect(0, 39, 320, 1, t.border);
        // the buttons still answer; remind which is which
        std::string hint;
        if (!answer_shown_) hint = "A: show answer";
        else {
            const char* keys[] = {"B", "Y", "A", "X"};
            for (size_t i = 0; i < 4 && i < labels_.size(); i++)
                hint += std::string(i ? "   " : "") + keys[i] + " " + labels_[i];
        }
        text(bottom, fonts_, 12, 222, hint, 12, t.dim);
        if (!card_note_.empty()) text(bottom, fonts_, 12, 46, fit(fonts_, card_note_, 12, 296), 12, t.dim);
        return;
    }
    if (!card_note_.empty())
        text(bottom, fonts_, 12, 50, fit(fonts_, card_note_, 12, 296), 12, t.accent, FACE_SANS_BOLD);
    else
        text(bottom, fonts_, 12, 50, fit(fonts_, button_hints(), 12, 296), 12, t.dim);
    text(bottom, fonts_, 12, 68, can_undo_ ? "START: decks   SELECT: undo" : "START: back to decks", 12, t.dim);
    if (season_) draw_icon(bottom, season_->icon, 298, 76, settings_.night, 90);  // the theme, faintly
    if (max_scroll() > 0 && scroll_ < max_scroll())
        text(bottom, fonts_, 12, 90, "More below ↓", 13, t.accent, FACE_SANS_BOLD);
    // only for cards that have such sections (Malleus extra resources, hints...)
    if (answer_shown_ && has_extra_) {
        // the first button that does it (a tap of the ring button counts), else none
        std::string key;
        for (auto& ab : assignable_buttons())
            if (ab.key && action_for(ab.id) == "extra") {
                key = ab.label;
                break;
            }
        button(bottom, fonts_,
               {{10, 112, 300, 34}, reveal_now_ ? "Hide extra sections" : "Show extra sections", "", key, t.hard},
               settings_.night);
    }
    for (auto& b : review_buttons()) button(bottom, fonts_, b, settings_.night);
}

// Confetti for a finished deck: pieces thrown up from behind the title that
// tumble (drawn narrower as they turn edge-on) and fall, gone by CONFETTI_MS.
static const int CONFETTI_MS = 1800;

static void draw_confetti(Canvas& c, const Theme& t, float ms, const SeasonTheme* season) {
    uint32_t cols[] = {t.again, t.learn_c, t.good, t.easy, t.new_c, rgba(0xf2, 0xc1, 0x2e), rgba(0xe8, 0x6a, 0xd0)};
    if (season)  // the theme's colours, and the accent
        for (int i = 0; i < 7; i++) cols[i] = i < 4 ? season->colours[i] : i == 4 ? t.accent : season->colours[i - 5];
    float s = ms / 1000.0f;
    float fade = std::clamp((CONFETTI_MS - ms) / 500.0f, 0.0f, 1.0f);
    uint32_t seed = 12345;
    auto rnd = [&] {
        seed = seed * 1103515245u + 12345u;
        return ((seed >> 8) & 0xFFFF) / 65535.0f;
    };
    for (int i = 0; i < 44; i++) {
        float ang = -3.1415927f / 2 + (rnd() - 0.5f) * 2.4f;  // mostly upwards
        float speed = 170 + rnd() * 220;
        float vx = std::cos(ang) * speed, vy = std::sin(ang) * speed;
        float delay = rnd() * 0.12f;
        float spin = 6 + rnd() * 10, phase = rnd() * 6.28f;
        uint32_t col = cols[i % 7];
        float tt = s - delay;
        if (tt < 0) continue;
        // air slows them; gravity takes over
        float drag = 1.6f;
        float k = (1 - std::exp(-drag * tt)) / drag;
        float x = 200 + vx * k, y = 86 + vy * k + 0.5f * 230 * tt * tt;
        float w = 8 * std::fabs(std::cos(spin * tt + phase)) + 1, h = 5;
        uint8_t alpha = (uint8_t)(255 * fade);
        c.fill_rect((int)std::lround(x - w / 2), (int)std::lround(y - h / 2), (int)std::lround(w), (int)h,
                    (col & 0x00FFFFFF) | ((uint32_t)alpha << 24));
    }
}

void App::draw_done() {
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    float age = (float)(pf_.local_clock_ms() - done_ms_);
    bool party = settings_.animations && age >= 0 && age < CONFETTI_MS;
    // the title pops in
    float title_px = 24;
    if (party && age < 320) {
        float k = age / 320.0f;
        title_px = 24 * (0.6f + 0.4f * k + 0.18f * std::sin(k * 3.1415927f));
    }
    if (party) draw_confetti(top, t, age, season_);
    text_centered(top, fonts_, {0, 70, 400, 34}, "Congratulations!", title_px, t.text, FACE_SANS_BOLD);
    if (party) animating_ = true;
    std::string msg = "You have finished this deck for now.";
    if (reviewed_) msg += " " + std::to_string(reviewed_) + " cards studied this session.";
    paragraph(top, fonts_, 40, 115, 320, msg, 15, t.dim);
    bottom.resize(320, 240, t.bg);
    button(bottom, fonts_, {{20, 90, 280, 50}, "Back to decks", "", "A"}, settings_.night);
    button(bottom, fonts_, {{20, 150, 280, 40}, "Study ahead, cram…", "", "Y", t.hard}, settings_.night);
}

// ---------------------------------------------------------------- settings

// Settings → Accent colour: the accent, by day and by night (brighter, for the dark background)
static const struct {
    const char *id, *name;
    uint32_t day, night;
} COLOURS[] = {
    {"theme", "Theme's", 0, 0},
    {"red", "Red", rgba(0xd3, 0x2f, 0x2f), rgba(0xe5, 0x53, 0x4b)},
    {"orange", "Orange", rgba(0xd9, 0x48, 0x0f), rgba(0xf7, 0x67, 0x07)},
    {"green", "Green", rgba(0x2b, 0x8a, 0x3e), rgba(0x37, 0xb2, 0x4d)},
    {"teal", "Teal", rgba(0x0c, 0x85, 0x99), rgba(0x15, 0xaa, 0xbf)},
    {"blue", "Blue", rgba(0x2f, 0x6f, 0xe0), rgba(0x4f, 0x8c, 0xf5)},
    {"purple", "Purple", rgba(0x70, 0x48, 0xe8), rgba(0x84, 0x5e, 0xf7)},
    {"pink", "Pink", rgba(0xd6, 0x33, 0x6c), rgba(0xf0, 0x65, 0x95)},
    {"graphite", "Graphite", rgba(0x49, 0x50, 0x57), rgba(0x6c, 0x75, 0x7d)},
};

static const char* SETTING_NAMES[] = {"Text size",          "Night mode",        "Theme",             "Accent colour",     "Hemisphere",        "Animations",        "Sounds",
                                      "Time zone",
                                      "Download images automatically", "Sync automatically", "Run card scripts",
                                      "Buttons", "Sign in again", "Replace this 3DS copy with the server's",
                                      "Check for updates", "About"};
static const int SETTING_COUNT = 16;
static const int SETTING_VISIBLE = 11;

void App::on_settings(const Input& in) {
    if (in.down & K_DOWN) setting_sel_ = (setting_sel_ + 1) % SETTING_COUNT;
    if (in.down & K_UP) setting_sel_ = (setting_sel_ + SETTING_COUNT - 1) % SETTING_COUNT;
    int delta = (in.down & K_RIGHT) ? 1 : (in.down & K_LEFT) ? -1 : 0;
    bool activate = (in.down & K_A) != 0;
    if (in.down & (K_B | K_SELECT | K_START)) {
        settings_.save(settings_path_);
        if (eng()->is_open()) {
            build_rows();
            mode_ = Mode::Decks;
        } else {
            mode_ = Mode::Setup;
        }
        return;
    }
    switch (setting_sel_) {
        case 0:
            if (delta) settings_.text_zoom = std::clamp(settings_.text_zoom + delta * 0.05f, 0.45f, 1.3f);
            break;
        case 1:
            if (delta || activate) settings_.night = !settings_.night;
            break;
        case 2:
            if (delta || activate) {
                auto& list = season_themes();
                int n = (int)list.size(), cur = 0;
                for (int k = 0; k < n; k++)
                    if (settings_.theme == list[k].id) cur = k;
                settings_.theme = list[(cur + (delta ? delta : 1) + n) % n].id;
            }
            break;
        case 3:
            if (delta || activate) {
                int n = (int)(sizeof COLOURS / sizeof *COLOURS), cur = 0;
                for (int k = 0; k < n; k++)
                    if (settings_.colour == COLOURS[k].id) cur = k;
                settings_.colour = COLOURS[(cur + (delta ? delta : 1) + n) % n].id;
            }
            break;
        case 4:
            if (delta || activate) settings_.southern = !settings_.southern;
            break;
        case 5:
            if (delta || activate) {
                settings_.animations = !settings_.animations;
                end_transition();
            }
            break;
        case 6:
            if (delta || activate) {
                settings_.sounds = !settings_.sounds;
                if (settings_.sounds && !sounds_ready_) sounds_ready_ = pf_.start_sounds();
                if (settings_.sounds) sfx(Sfx::Toggle);
                else sfx_played_ = true;  // and no click for turning them off
            }
            break;
        case 7:
            if (delta) {
                settings_.minutes_west = settings_.minutes_west.value_or(0) - delta * 30;
                settings_.tz_auto = false;
            }
            if (activate) settings_.tz_auto = true;
            break;
        case 8:
            if (delta || activate) settings_.auto_media = !settings_.auto_media;
            break;
        case 9:
            if (delta) settings_.auto_sync = (settings_.auto_sync + delta + 4) % 4;
            break;
        case 10:
            if (delta || activate) settings_.run_scripts = !settings_.run_scripts;
            break;
        case 11:
            if (activate || delta) open_buttons(0, Mode::Settings);
            break;
        case 12:
            if (activate) {
                mode_ = Mode::Setup;  // choose AnkiWeb or your own server; B comes back
                dirty = true;
            }
            break;
        case 13:
            if (activate) {
                if (settings_.hkey.empty()) show_message("Not signed in", "Sign in first.", Mode::Settings);
                else confirm_download(true);
            }
            break;
        case 14:
            if (delta) settings_.check_updates = !settings_.check_updates;
            else if (activate) update_flow(false);
            break;
        case 15:
            if (activate)
                show_message("About " APP_NAME,
                             std::string("Version " ANKI3DS_VERSION_LABEL ". ") +
                                 (settings_.hkey.empty()
                                      ? std::string("Not signed in.")
                                      : "Syncs with " +
                                            (settings_.endpoint == "https://sync.ankiweb.net/"
                                                 ? std::string("AnkiWeb")
                                                 : server_host(settings_.endpoint)) +
                                            (settings_.username.empty() ? "" : " as " + settings_.username) + ".") +
                                 "\n\nLogs for bug reports: " + pf_.data_dir() +
                                 "/ (log.txt, timing.txt, net-log.txt). Report problems at "
                                 "github.com/Sabicool/clamshell/issues\n\n"
                                 "Unofficial: not made by the Anki team. " +
                                 (std::string(eng()->name()) == "Anki backend"
                                      ? "Runs Anki's own backend (Anki 26.09.4) for scheduling and sync."
                                      : "Scheduling is a port of Anki 26.08 (FSRS, load balancer, fuzz) verified against "
                                        "the real engine.") +
                                 "\fUses SQLite, zstd, mbedTLS, curl, litehtml, QuickJS, stb, IJG libjpeg, libspng, zlib, "
                                 "nanosvg, nlohmann/json, Twemoji and DejaVu fonts.",
                             Mode::Settings);
            break;
    }
    if (delta || (activate && setting_sel_ <= 6)) settings_.save(settings_path_);
}

void App::draw_settings() {
    const Theme& t = theme(settings_.night);
    top.resize(400, 240, t.bg);
    draw_header(top, "Settings", settings_.username);
    if (setting_sel_ < setting_scroll_) setting_scroll_ = setting_sel_;
    if (setting_sel_ >= setting_scroll_ + SETTING_VISIBLE) setting_scroll_ = setting_sel_ - SETTING_VISIBLE + 1;
    float hl = 26 + glide(setting_glide_, setting_sel_ * 19.0f, 19 * SETTING_VISIBLE) - setting_scroll_ * 19;
    top.push_clip({0, 26, 400, 19 * SETTING_VISIBLE});
    top.fill_round_rect(4, (int)std::lround(hl), 392, 19, 6, t.accent);
    top.pop_clip();
    for (int i = setting_scroll_; i < SETTING_COUNT && i < setting_scroll_ + SETTING_VISIBLE; i++) {
        int y = 26 + (i - setting_scroll_) * 19;
        bool sel = std::fabs(y - hl) < 9.5f;
        uint32_t tc = sel ? t.accent_text : t.text;
        text(top, fonts_, 14, (float)y + 2, SETTING_NAMES[i], 14, tc);
        std::string value;
        switch (i) {
            case 0: value = "‹ " + std::to_string((int)std::lround(settings_.text_zoom * 100)) + "% ›"; break;
            case 1: value = settings_.night ? "On" : "Off"; break;
            case 2: {
                std::string name = "Off";
                for (auto& th : season_themes())
                    if (settings_.theme == th.id) name = th.name;
                if (settings_.theme == "seasonal" && season_) name += std::string(" (") + season_->name + ")";
                else if (season_ && name != season_->name) name = season_->name;  // Christmas in the south
                value = "‹ " + name + " ›";
                break;
            }
            case 3: {
                std::string name = "Theme's";
                for (auto& c : COLOURS)
                    if (settings_.colour == c.id) name = c.name;
                value = "‹ " + name + " ›";
                break;
            }
            case 4: value = std::string("‹ ") + (settings_.southern ? "Southern" : "Northern") + " ›"; break;
            case 5: value = settings_.animations ? "On" : "Off"; break;
            case 6: value = !settings_.sounds ? "Off" : sounds_ready_ ? "On" : "On (no sound)"; break;
            case 7:
                value = "‹ " + fmt_offset(settings_.minutes_west.value_or(0)) + (settings_.tz_auto ? " (auto)" : "") + " ›";
                break;
            case 8: value = settings_.auto_media ? "On" : "Off"; break;
            case 9: {
                static const char* names[] = {"Off", "When opened", "After studying", "Both"};
                value = std::string("‹ ") + names[settings_.auto_sync & 3] + " ›";
                break;
            }
            case 10: value = settings_.run_scripts ? "On" : "Off"; break;
            case 11: value = "›"; break;
            case 12: value = settings_.hkey.empty() ? "Not signed in" : "Signed in"; break;
            case 14: value = std::string("‹ ") + (settings_.check_updates ? "Daily" : "Off") + " ›"; break;
            default: break;
        }
        if (!value.empty()) text(top, fonts_, 386 - text_w(fonts_, value, 14), (float)y + 2, value, 14, tc);
    }
    bottom.resize(320, 240, t.bg);
    std::string help;
    switch (setting_sel_) {
        case 0: help = "Cards are styled for big screens. Shrink or enlarge card text with ◀ ▶."; break;
        case 1: help = "Dark background for cards and menus."; break;
        case 2:
            help = "Off keeps the plain look. Seasonal follows the date: petals in spring, fireflies in summer, "
                   "leaves in autumn and snow in winter, with Christmas, New Year and Halloween around their days. "
                   "Or pick one to keep all year. Snow and the like only drift on the menus (never over cards) and "
                   "stay still when Animations is off.";
            break;
        case 3:
            help = "The colour of the highlight, buttons and other accents. Theme's uses the theme's own colour "
                   "(red at Christmas, orange at Halloween), or blue when Theme is off.";
            break;
        case 4:
            help = "Which half of the world you're in, so that Seasonal brings snow in July in Australia and in "
                   "January in Europe, and Christmas comes in summer in the south, with blossoms instead of snow.";
            break;
        case 5:
            help = "Screens slide and fade into each other, buttons sink when pressed, the highlight glides "
                   "between rows, and confetti for a finished deck. Cards themselves are never animated, so "
                   "studying is just as quick either way.";
            break;
        case 6:
            help = sounds_ready_ || !settings_.sounds
                       ? "Soft clicks in the menus, a chime for each rating and for a finished deck. The 3DS's "
                         "volume slider sets how loud."
                       : "This 3DS can't play sounds yet: it needs its sound firmware copied to the SD card "
                         "(sdmc:/3ds/dspfirm.cdc). Run the DSP1 app once, then restart Clamshell.";
            break;
        case 7:
            help = "The 3DS clock has no time zone. 'Auto' uses the offset desktop Anki last recorded, so daylight "
                   "saving follows your other devices after a sync. Use ◀ ▶ to set it by hand, A to go back to auto. "
                   "The server refuses syncs if clocks disagree by more than 5 minutes.";
            break;
        case 8: help = "When you open a deck, fetch any of its images that aren't on the SD card yet."; break;
        case 9:
            help = "Sync when Clamshell opens, after you finish studying a deck, both, or only when you press X. "
                   "If it can't connect (for example away from home), it says so on the deck list and you can "
                   "keep studying.";
            break;
        case 10:
            help = "Runs the JavaScript in card templates (for example Malleus one-by-one clozes: press ▶ to reveal "
                   "the next line, ◀ to hide it). Turn off if a deck's cards misbehave.";
            break;
        case 11:
            help = "Choose what L, R, ZL, ZR and ◀ ▶ do while reviewing: page, extra sections, undo, flags, or a "
                   "keyboard key for decks with their own shortcuts. Press A to open.";
            break;
        case 12: help = "Sign in again or switch between AnkiWeb and your own server. Now: " + settings_.endpoint; break;
        case 13:
            help = "Downloads the whole collection from the sync server again. Reviews on this 3DS that haven't "
                   "been synced will be lost.";
            break;
        case 14:
            help = pf_.update_asset().empty()
                       ? "This copy can't update itself: get new versions from github.com/" CLAMSHELL_REPO "/releases."
                       : "Once a day, when Clamshell opens, look on GitHub for a newer version and offer to install it. "
                         "◀ ▶: daily or off. A: look now.";
            break;
        default: help = "Version " ANKI3DS_VERSION_LABEL ". Press A for sync details, where the logs are, and how to report a problem."; break;
    }
    paragraph(bottom, fonts_, 12, 12, 296, help, 14, t.text);
    text(bottom, fonts_, 12, 214, "A: select   ◀ ▶: change   B: back", 12, t.dim);
    {
        int bar_h = 19 * SETTING_VISIBLE * SETTING_VISIBLE / SETTING_COUNT;
        int bar_y = 26 + (19 * SETTING_VISIBLE - bar_h) * setting_scroll_ / (SETTING_COUNT - SETTING_VISIBLE);
        top.fill_round_rect(397, bar_y, 2, bar_h, 1, t.border);
    }
}

// ---------------------------------------------------------------- message

// A body may end in "\f" plus small print, shown under the OK button.
void App::draw_message() {
    const Theme& t = theme(settings_.night);
    size_t ff = message_body_.find('\f');
    std::string body = message_body_.substr(0, ff);
    top.resize(400, 240, t.bg);
    text_centered(top, fonts_, {0, 30, 400, 30}, message_title_, 20, t.text, FACE_SANS_BOLD);
    // Long messages get a smaller size rather than running off the screen
    if (paragraph(top, fonts_, 30, 75, 340, body, 14, t.text) > 236) {
        top.resize(400, 240, t.bg);
        text_centered(top, fonts_, {0, 22, 400, 30}, message_title_, 20, t.text, FACE_SANS_BOLD);
        paragraph(top, fonts_, 24, 60, 352, body, 12, t.text);
    }
    bottom.resize(320, 240, t.bg);
    if (message_title_.compare(0, 6, "About ") == 0) {
        // the app's icon and name above OK
        std::string fonts = pf_.fonts_dir();
        if (auto img = load_media_image(fonts.substr(0, fonts.rfind('/')) + "/logo", "icon72.png"))
            bottom.draw_image(*img, 24, 12, 72, 72);
        text(bottom, fonts_, 112, 22, APP_NAME, 24, t.text, FACE_SANS_BOLD);
        text(bottom, fonts_, 113, 56, "Version " ANKI3DS_VERSION_LABEL, 13, t.dim);
        button(bottom, fonts_, {{20, 94, 280, 42}, "OK", "", "A"}, settings_.night);
        button(bottom, fonts_, {{20, 142, 280, 36}, "Check for updates", "", "Y", t.hard}, settings_.night);
    } else {
        button(bottom, fonts_, {{20, 90, 280, 50}, "OK", "", "A"}, settings_.night);
    }
    if (ff != std::string::npos)
        paragraph(bottom, fonts_, 24, message_title_.compare(0, 6, "About ") == 0 ? 186 : 160, 272,
                  message_body_.substr(ff + 1), 11, t.dim);
}

// After a rating, a round badge in the middle of the top screen, over the
// next card: a red cross for Again, and a tick for the others in the colour of
// their button. It pops in, holds, and fades by FLASH_MS, so a mistaken press
// is noticed (SELECT undoes it) without slowing the next card.
static const int FLASH_MS = 700;

void App::draw_rating_flash() {
    int64_t age = pf_.local_clock_ms() - flash_ms_;
    if (age >= FLASH_MS || age < 0 || mode_ != Mode::Review || loading_card_) {
        flash_rating_ = 0;
        return;
    }
    const Theme& t = theme(settings_.night);
    uint32_t col = flash_rating_ == 1 ? t.again : flash_rating_ == 2 ? t.hard : flash_rating_ == 3 ? t.good : t.easy;
    float k = age / (float)FLASH_MS;
    float pop = std::min(1.0f, age / 90.0f);
    float scale = 0.8f + 0.2f * (1 - (1 - pop) * (1 - pop));
    float fade = k < 0.45f ? 1.0f : 1.0f - (k - 0.45f) / 0.55f;
    fade = fade * fade * (3 - 2 * fade);  // smoothstep
    const float cx = 200, cy = 120, R = 30 * scale, ring = 3 * scale, w = 4.2f * scale;
    // the mark, in units of R: a tick or a cross
    float seg[3][4];
    int nseg;
    if (flash_rating_ == 1) {
        nseg = 2;
        float a = 0.36f;
        float s0[4] = {-a, -a, a, a}, s1[4] = {-a, a, a, -a};
        std::copy(s0, s0 + 4, seg[0]);
        std::copy(s1, s1 + 4, seg[1]);
    } else {
        nseg = 2;
        float s0[4] = {-0.42f, 0.02f, -0.12f, 0.32f}, s1[4] = {-0.12f, 0.32f, 0.44f, -0.30f};
        std::copy(s0, s0 + 4, seg[0]);
        std::copy(s1, s1 + 4, seg[1]);
    }
    uint32_t disc = settings_.night ? rgba(36, 36, 40) : rgba(255, 255, 255);
    int x0 = (int)(cx - R - 2), x1 = (int)(cx + R + 2), y0 = (int)(cy - R - 2), y1 = (int)(cy + R + 2);
    for (int y = y0; y <= y1; y++) {
        for (int x = x0; x <= x1; x++) {
            float px = x + 0.5f - cx, py = y + 0.5f - cy;
            float d = std::sqrt(px * px + py * py);
            float in_disc = std::clamp(R - d + 0.5f, 0.0f, 1.0f);
            if (in_disc <= 0) continue;
            // a faint shadow-free disc, its rim in the rating's colour
            float in_ring = std::clamp(d - (R - ring) + 0.5f, 0.0f, 1.0f) * in_disc;
            float mark = 0;
            for (int i = 0; i < nseg; i++) {
                float ax = seg[i][0] * R, ay = seg[i][1] * R, bx = seg[i][2] * R, by = seg[i][3] * R;
                float vx = bx - ax, vy = by - ay;
                float h = std::clamp(((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy), 0.0f, 1.0f);
                float dx = px - ax - vx * h, dy = py - ay - vy * h;
                float dist = std::sqrt(dx * dx + dy * dy);
                mark = std::max(mark, std::clamp(w - dist + 0.5f, 0.0f, 1.0f));
            }
            top.blend(x, y, disc, (uint8_t)(235 * in_disc * fade));
            float c = std::max(in_ring, mark);
            if (c > 0) top.blend(x, y, col, (uint8_t)(255 * c * fade));
        }
    }
}

// Works out the theme to show (Settings → Theme, and for "seasonal" today's
// date), and starts its particles when that changes.
void App::apply_theme() {
    time_t now = (time_t)(pf_.local_clock_ms() / 1000);
    struct tm tmv;
    gmtime_r(&now, &tmv);  // the clock is local time
    std::string key = settings_.theme + (settings_.southern ? "/s/" : "/n/") + std::to_string(tmv.tm_year) + "-" +
                      std::to_string(tmv.tm_yday) + (settings_.night ? "/night" : "/day") +
                      (settings_.animations ? "/moving" : "") + "/" + settings_.colour;
    if (key == season_key_) return;
    season_key_ = key;
    season_ = resolve_theme(settings_.theme, settings_.southern, tmv.tm_mon + 1, tmv.tm_mday);
    uint32_t day = season_ ? season_->accent_day : 0, night = season_ ? season_->accent_night : 0;
    for (auto& c : COLOURS)
        if (settings_.colour == c.id && c.day) day = c.day, night = c.night;
    ui::set_accent(day, night);
    fx_.start(settings_.animations ? season_ : nullptr, settings_.night, 400, 240);
    fx_base_.reset();
}

// particles drift on the menus' top screen, never over a card
bool App::fx_mode() const { return mode_ != Mode::Review; }

void App::draw() {
    dirty = false;
    draws++;
    animating_ = false;
    apply_theme();
    // a new screen: keep the old one to fade from
    if (settings_.animations && drawn_any_ && drawn_mode_ != mode_ && has_transitions(drawn_mode_) &&
        has_transitions(mode_)) {
        trans_old_top_ = std::make_unique<Canvas>(top);
        trans_old_bottom_ = std::make_unique<Canvas>(bottom);
        trans_ms_ = pf_.local_clock_ms();
        trans_frames_ = 0;
        trans_dir_ = depth(mode_) >= depth(drawn_mode_) ? 1 : -1;
    } else if (drawn_mode_ != mode_) {
        end_transition();
    }
    drawn_mode_ = mode_;
    drawn_any_ = true;
    // a press that changed the screen isn't a press on the new one
    if (press_mode_ != mode_) ui::set_press({});
    ui::begin_buttons();
    switch (mode_) {
        case Mode::Setup: draw_setup(); break;
        case Mode::Decks: draw_decks(); break;
        case Mode::Review:
            draw_review();
            if (flash_rating_) draw_rating_flash();
            if (ring_open_) draw_ring();
            break;
        case Mode::Done: draw_done(); break;
        case Mode::Settings: draw_settings(); break;
        case Mode::Buttons: draw_buttons(); break;
        case Mode::DeckMenu: draw_deck_menu(); break;
        case Mode::Optimise: draw_optimise(); break;
        case Mode::Message: draw_message(); break;
        case Mode::Update: draw_update(); break;
        case Mode::ConfirmDownload: {
            const Theme& t = theme(settings_.night);
            top.resize(400, 240, t.bg);
            text_centered(top, fonts_, {0, 30, 400, 30},
                          download_requested_ ? "Replace this copy?" : "Full download needed", 20, t.text,
                          FACE_SANS_BOLD);
            std::string lost = unsynced_reviews_ == 0
                                   ? "Nothing done on this 3DS is waiting to sync, so no reviews will be lost."
                               : unsynced_reviews_ == 1
                                   ? "1 review done on this 3DS since the last sync will be lost."
                                   : std::to_string(unsynced_reviews_) +
                                         " reviews done on this 3DS since the last sync will be lost.";
            paragraph(top, fonts_, 30, 75, 340,
                      std::string(download_requested_
                                      ? "Download the whole collection from the sync server and replace the one "
                                        "on this 3DS?"
                                      : "The server's collection changed in a way that can't be merged (for "
                                        "example a note type was edited on desktop). Download the server's copy "
                                        "to replace the one on this 3DS?") +
                          "\n\n" + lost,
                      14, t.text);
            bottom.resize(320, 240, t.bg);
            button(bottom, fonts_, {{20, 60, 280, 50}, "Download from server", "", "A", t.again}, settings_.night);
            button(bottom, fonts_, {{20, 125, 280, 40}, "Not now", "", "B", t.hard}, settings_.night);
            break;
        }
    }
    // the theme's particles: drawn over the new screen, or after the transition
    if (fx_.active() && fx_mode()) {
        if (!fx_base_) fx_base_ = std::make_unique<Canvas>(top);
        else *fx_base_ = top;
        fx_.forget_patches();
        fx_.set_backdrop(mode_ == Mode::Decks ? deck_scene() : nullptr);
        fx_.set_in_front(mode_ == Mode::Decks && stereo_depth_ > 0 && deck_scene());
        if (!trans_old_top_) fx_.draw(top, *fx_base_, theme(settings_.night).bg);
    } else {
        fx_base_.reset();
    }
    if (trans_old_top_) {
        if (!trans_new_top_) {
            trans_new_top_ = std::make_unique<Canvas>(top);
            trans_new_bottom_ = std::make_unique<Canvas>(bottom);
        } else {
            *trans_new_top_ = top;
            *trans_new_bottom_ = bottom;
        }
        compose_transition();
    }
}

}  // namespace anki
