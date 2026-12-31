// The Clamshell application: screens, input handling and flows. Platform code
// (3ds/source/main.cpp, host/sim.cpp) feeds input and shows the two canvases.
#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "buttons.h"
#include "season.h"
#include "sfx.h"
#include "updater.h"
#include "collection.h"
#include "engine.h"
#include "queue.h"
#include "render/card_view.h"
#include "render/fonts.h"
#include "template.h"
#include "ui.h"
#include "js/card_js.h"
#include "worker.h"

namespace anki {

enum Key : uint32_t {
    K_A = 1 << 0, K_B = 1 << 1, K_X = 1 << 2, K_Y = 1 << 3, K_L = 1 << 4, K_R = 1 << 5,
    K_UP = 1 << 6, K_DOWN = 1 << 7, K_LEFT = 1 << 8, K_RIGHT = 1 << 9, K_START = 1 << 10, K_SELECT = 1 << 11,
    K_ZL = 1 << 12, K_ZR = 1 << 13,
    // the circle pad or C-stick pushed one way: arrows in the menus, ignored while studying
    K_PAD_UP = 1 << 14, K_PAD_DOWN = 1 << 15, K_PAD_LEFT = 1 << 16, K_PAD_RIGHT = 1 << 17,
};

struct Input {
    uint32_t down = 0;  // pressed this frame
    uint32_t held = 0;
    bool touch_down = false;  // touch started this frame
    bool touching = false;
    int tx = 0, ty = 0;
    int scroll = 0;    // circle pad / c-stick vertical, pixels per frame (+ = down)
    int scroll_x = 0;  // and horizontal (+ = right)
    int stick_x = 0, stick_y = 0;  // circle pad or C-stick, whichever is further out, -156..156 (+y = up), for the ring
};

class Platform {
public:
    virtual ~Platform() = default;
    virtual std::string data_dir() = 0;
    virtual std::string fonts_dir() = 0;
    // System keyboard. Returns false if cancelled.
    virtual bool keyboard(const std::string& hint, const std::string& initial, bool password, std::string& out) = 0;
    // Show the canvases right now (used for progress during long operations).
    virtual void present(const Canvas& top, const Canvas& bottom) = 0;
    // The console clock: local wall-clock time expressed as if it were UTC.
    virtual int64_t local_clock_ms() = 0;
    // Default timezone guess in minutes west of UTC (desktop: system tz).
    virtual std::optional<int32_t> system_minutes_west() { return std::nullopt; }
    virtual bool net_up(std::string& err) = 0;
    virtual void net_down() = 0;
    // Updating the app itself (app/updater.h). The release file that updates
    // this copy ("clamshell.cia" or "clamshell.3dsx"), or "" if it can't.
    virtual std::string update_asset() { return ""; }
    // Downloads `url` (size bytes) and installs it over this copy, with the
    // network up. progress(done, total) returns false to stop.
    virtual bool install_update(const std::string& url, size_t size,
                                const std::function<bool(size_t, size_t)>& progress, std::string& err) {
        err = "This copy can't update itself.";
        return false;
    }
    // Asked after an update is installed: start the new version once the app
    // has closed. False if the user has to open it again themselves.
    virtual bool restart_after_exit() { return false; }
    // Interface sounds (app/sfx.h). start_sounds gets them ready and says
    // whether this console can play them; play does nothing until then.
    virtual bool start_sounds() { return false; }
    virtual void play(Sfx) {}
};

struct Settings {
    std::string endpoint = "https://sync.ankiweb.net/";
    std::string hkey;
    std::string username;
    std::optional<int32_t> minutes_west;
    bool tz_auto = true;  // follow the offset desktop Anki records (handles daylight saving)
    float text_zoom = 0.75f;
    bool night = false;
    bool auto_media = true;  // fetch a deck's images when you open it after a sync
    bool reveal_hidden = false;  // no longer used: ZR now opens extra sections for one card (App::reveal_now_)
    bool run_scripts = true;     // run card templates' JavaScript (QuickJS)
    int auto_sync = 3;           // 0 off, 1 when the app opens, 2 after studying, 3 both
    bool scratchpad = false;     // bottom screen is a stylus scratchpad while reviewing
    std::string ring_button = "ZR";  // hold it to open the ring (tap: its usual action)
    ButtonMap buttons = default_buttons();         // for every note type
    std::map<std::string, ButtonMap> nt_buttons;   // note type id -> its own set
    bool animations = true;       // screen transitions, pressed buttons, the gliding highlight, confetti
    bool sounds = true;           // clicks and chimes (app/sfx.h)
    std::string theme = "off";    // app/season.h: "off", "seasonal" or one theme's id
    bool southern = false;        // for "seasonal": seasons of the southern hemisphere
    std::string colour = "theme";  // the highlight colour: "theme" (the theme's, else blue) or one of COLOURS
    bool check_updates = true;    // look for a newer Clamshell once a day
    int64_t update_checked_day = 0;  // the day (local) it last looked
    void load(const std::string& path);
    void save(const std::string& path) const;
};

enum class Mode { Setup, Decks, Review, Done, Settings, Message, ConfirmDownload, Buttons, DeckMenu, Optimise, Update };

class App {
public:
    explicit App(Platform& p);
    ~App();
    void init();
    // The lid was closed or the HOME Menu opened, and then the app came back:
    // time away doesn't count towards the card's answer time.
    void on_pause();
    void on_resume();
    // Runs one frame. Returns false when the user asks to quit.
    bool frame(const Input& raw);
    // The top screen for each eye with the 3D slider at `depth` (0..1): the
    // deck list's scene sits behind the screen. False where the screen is flat
    // (show `top` to both eyes).
    bool stereo(float depth, Canvas& left, Canvas& right);
    // The 3D slider, before each frame: particles come out of the screen in 3D
    void set_stereo_depth(float depth);
    float stereo_depth_ = 0;
    Rect sel_bar_{0, 0, 0, 0};  // the deck highlight as last drawn, for 3D
    Canvas top{400, 240}, bottom{320, 240};
    bool dirty = true;
    uint32_t draws = 0;  // goes up whenever top or bottom is redrawn: the platform copies them to the screens then
    // writes the timing log kept in memory (also when the app is about to crash)
    void flush_logs();
    void note(const std::string& line);  // a line in timing.txt
    int worker_core() const { return worker_.core(); }
    int prep_core() const { return prep_.core(); }
    Mode mode() const { return mode_; }
    // preparing a card, or a press waiting on the background (for the test drivers)
    bool busy() const { return loading_card_ || pending_reveal_ || pending_rating_ >= 0 || job_pending_; }
    // Test hook for the simulator: select the first deck row whose name contains `needle`.
    bool debug_select(const std::string& needle);
    // an update was installed and the platform will start it when the app closes
    bool restart_requested() const { return restart_requested_; }
    // something is still moving on screen (for the test drivers' screenshots)
    bool animating() const { return animating_ || trans_old_top_ != nullptr || flash_rating_ != 0; }

private:
    Platform& pf_;
    // updates (app/updater.h)
    std::optional<Release> update_;  // shown on the update screen
    bool update_installed_ = false, quit_ = false, restart_requested_ = false;
    std::string update_status_;      // what went wrong, under the buttons
    Mode update_return_ = Mode::Decks;
    int update_scroll_ = 0, update_notes_end_ = 0;  // the notes scroll with ▲ ▼
    void update_flow(bool automatic);
    void install_update_flow();
    void on_update(const Input& in);
    void draw_update();
    FontLib fonts_;
    Settings settings_;
    std::unique_ptr<Engine> engine_;  // the collection: Anki's backend or the C++ port
    // Answers are saved on worker_ while the next card is already showing.
    // Everything else reaches the collection through eng(), which first waits
    // for that and applies its result, so calls never overlap or reorder.
    // the collection: core 1 (core 2 goes to prep_)
    Worker worker_{1024 * 1024, {1, -2}};
    // Prepares cards ahead (decoding their images, the slowest part on a 3DS,
    // running their scripts, laying them out) on its own thread, so the
    // interface never waits and collection calls never queue behind it.
    // HTML layout and card scripts recurse deeply; core 2 if the app has it, else the app's own core
    Worker prep_{4 * 1024 * 1024, {2, -2}};
    // writes screen-sized copies of slow images to the SD card (image cache)
    Worker files_{64 * 1024, {-2}};
    SyncState sync_state_;  // shown on the deck screen
    void refresh_sync_state();
    struct AnswerJob {
        bool ok = false;
        std::string err, io;
        std::optional<StudyCard> card;  // what the backend says comes next
        DeckCounts counts;
        int64_t next_id = 0;
        bool can_undo = false;
        std::optional<StudyCard> next_render;  // the card after that, rendered by Anki
        int64_t started_ms = 0, saved_ms = 0;
    };
    AnswerJob job_;
    bool job_pending_ = false;
    std::atomic<bool> job_done_{false};
    int64_t pending_id_ = 0;  // the card shown before the backend confirmed it
    Engine* eng();
    void finish_job();
    void apply_job();
    void present_card(const std::string& err);  // shows card_, the result of next()
    std::string col_path_, media_dir_, settings_path_;
    Mode mode_ = Mode::Setup;
    std::string message_title_, message_body_;
    Mode message_return_ = Mode::Decks;
    std::string status_;  // one-line status on the deck screen

    // deck list
    struct DeckRow {
        int64_t id;
        std::string name;
        std::string full_name;
        int depth;
        bool has_children;
        bool collapsed;
        DeckCounts counts;
        bool filtered = false;
    };
    std::vector<DeckRow> rows_;
    std::vector<int64_t> collapsed_local_;
    int sel_ = 0, list_scroll_ = 0;
    int64_t preset_deck_ = -1;  // cached preset name for the selected deck
    std::string preset_name_;

    // review
    int64_t deck_id_ = 0;
    std::unique_ptr<CardView> view_;
    std::optional<StudyCard> card_;  // the card on screen
    DeckCounts counts_;              // today's remaining counts
    int64_t next_id_ = 0;            // the card likely to come next, for preparing it
    bool can_undo_ = false;
    std::vector<std::string> labels_;
    RenderedCard rendered_;
    std::unique_ptr<js::CardScript> script_;
    std::map<std::string, std::string> js_storage_;  // sessionStorage/localStorage for the session
    std::string current_html_;
    void render_current();
    void free_for_card();  // memory ran out: drops what can be made again
    CardViewOptions view_options() const;
    // The likely next card, laid out while the answer is on screen so it
    // appears as soon as the answer is saved. Thrown away if a different card comes up.
    struct Prefetch {
        int64_t card_id = 0;
        StudyCard card;
        RenderedCard rendered;
        std::unique_ptr<js::CardScript> script;
        std::map<std::string, std::string> storage;  // the script's copy of js_storage_
        std::string html;
        std::unique_ptr<CardView> view;
    };
    std::unique_ptr<Prefetch> prefetch_;  // ready to show
    // Being prepared on prep_ (its images decoded, script run, laid out).
    struct PrefetchJob {
        int64_t card_id = 0;
        std::atomic<bool> done{false};
        std::unique_ptr<Prefetch> result;  // null if it couldn't be rendered
        double ms = 0;
    };
    std::shared_ptr<PrefetchJob> prefetch_job_;
    bool prefetch_due_ = false;
    void cancel_prefetch();
    void start_prefetch();                               // for next_id_
    void prepare_prefetch(std::shared_ptr<PrefetchJob> job, const StudyCard& c);  // the prep_ part
    void submit_prep(std::shared_ptr<PrefetchJob> job, StudyCard c, CardViewOptions opt, bool scripts,
                     std::string dir, std::map<std::string, std::string> storage);
    void collect_prefetch();                             // takes a finished job's result
    // The answer side of the card on screen, prepared on prep_ while the
    // question is showing: its script (in script_) and layout.
    struct AheadJob {
        std::atomic<bool> done{false};
        std::string html;
        std::unique_ptr<CardView> view;
        CardViewOptions opts;
        double ms = 0;
        bool failed = false;
        // its own script, run on the question and then the answer, with a copy
        // of the storage: the one on screen stays free for keys (ZL etc.)
        std::unique_ptr<js::CardScript> script;
        std::map<std::string, std::string> storage;
    };
    std::shared_ptr<AheadJob> ahead_;
    void start_answer_ahead();
    // before the main thread touches script_ or js_storage_ itself
    void settle_prep();
    void write_logs_in_background();
    // drops prepared cards and decoded images: a sync or full download needs the memory
    void free_for_network();
    int unsynced_reviews_ = 0;  // shown before a full download replaces this copy
    bool download_requested_ = false;  // chosen in Settings rather than required by the server
    void confirm_download(bool requested);

    // touch menu (bury, suspend, flag, mark, scratchpad) and the scratchpad itself
    bool menu_open_ = false;
    bool card_marked_ = false;
    std::string card_note_;  // e.g. "Flagged blue", shown on the bottom screen
    Canvas scratch_{320, 240};
    int pen_x_ = -1, pen_y_ = -1;
    void clear_scratch();
    void on_menu(const Input& in);
    void draw_menu();
    void card_action(CardAction op, int flag = 0);

    // magnifier: part of the card, redrawn at 1.2x to 3x on the bottom screen
    bool zoom_open_ = false;
    float zoom_scale_ = 2.0f;
    float zoom_x_ = 0, zoom_y_ = 0;  // top-left of the magnified area, in card pixels
    Canvas zoom_{320, 206};
    bool zoom_dirty_ = true;
    int zoom_pen_x_ = -1, zoom_pen_y_ = -1;
    void open_zoom();
    void clamp_zoom();
    void on_zoom(const Input& in);
    void draw_zoom();

    // button assignments (app/buttons.h)
    int64_t current_mid_ = 0;  // note type of the card on screen
    std::string current_nt_name_;
    std::string action_for(const std::string& button) const;
    void run_action(const std::string& action);
    std::string button_hints() const;
    int current_preset() const;
    void apply_preset(const Preset& p);
    int btn_sel_ = 0, btn_scroll_ = 0;
    // the ring (hold the ring button, push the circle pad, let go)
    bool ring_pending_ = false, ring_open_ = false;
    int ring_sel_ = -1, ring_frames_ = 0, ring_stick_x_ = 0, ring_stick_y_ = 0;
    int64_t ring_open_ms_ = 0;
    int64_t ring_press_ms_ = 0;
    uint32_t ring_key() const;
    bool on_ring(const Input& in);  // true if the ring took this frame's input
    void draw_ring();
    // a tick or cross over the next card for a moment after each rating
    int flash_rating_ = 0;  // 1..4, 0 = none
    int64_t flash_ms_ = 0;
    void draw_rating_flash();
    int64_t btn_mid_ = 0;  // 0: editing the set for all note types
    Mode btn_return_ = Mode::Settings;
    void open_buttons(int64_t mid, Mode ret);
    void on_buttons(const Input& in);
    void draw_buttons();
    bool answer_shown_ = false;
    int scroll_ = 0;
    bool has_extra_ = false;  // the card has sections "Show extra sections" opens
    int64_t shown_at_ms_ = 0;
    int64_t paused_at_ms_ = 0;
    int reviewed_ = 0;

    // settings
    int setting_sel_ = 0, setting_scroll_ = 0;

    // Animations and sounds (Settings). All of them are drawn in the time they
    // take, not a number of frames, so a slow frame shortens them, never stalls.
    bool sounds_ready_ = false;
    bool sfx_played_ = false;  // this frame, so the menus' click doesn't follow a chime
    void sfx(Sfx s);
    bool animating_ = false;  // draw again next frame
    bool confirm_quit_ = false;  // the deck list is asking "Quit Clamshell?"
    // Settings → Theme (app/season.h): the one showing, its particles and the
    // top screen as drawn without them
    const SeasonTheme* season_ = nullptr;
    std::string season_key_;  // what season_ was worked out from
    Particles fx_;
    std::unique_ptr<Canvas> fx_base_;
    std::unique_ptr<Canvas> scene_;  // the theme's scene behind the deck list, drawn once
    std::unique_ptr<Canvas> scene_back_, scene_mid_;  // its layers, for 3D
    std::string scene_key_;
    const Canvas* deck_scene();      // nullptr: no theme, or no scene for it
    void apply_theme();
    bool fx_mode() const;
    // the highlight in a list glides to the chosen row
    struct Glide {
        float y = -1e9f;
        int64_t ms = 0;
    };
    Glide deck_glide_, menu_glide_, btn_glide_, setting_glide_;
    float glide(Glide& g, float target, float jump);
    // a press: the button sinks while held (ui::Press)
    Mode press_mode_ = Mode::Setup;  // the screen the press began on
    void update_press(const Input& in);
    // between screens: the old one fades out as the new one slides in
    std::unique_ptr<Canvas> trans_old_top_, trans_old_bottom_, trans_new_top_, trans_new_bottom_;
    int64_t trans_ms_ = 0;
    int trans_dir_ = 1, trans_frames_ = 0;
    Mode drawn_mode_ = Mode::Setup;
    bool drawn_any_ = false;
    void compose_transition();
    void end_transition();
    int64_t done_ms_ = 0;  // when the Congratulations screen appeared (its confetti)

    void open_collection();
    void configure_clock();
    void build_rows();
    void draw();
    void draw_setup();
    void draw_decks();
    void draw_review();
    void draw_done();
    void draw_settings();
    void draw_message();
    void draw_header(Canvas& c, const std::string& title, const std::string& right);
    void progress(const std::string& title, const std::string& detail, float frac = -2);
    void run_busy(const std::string& title, const std::string& detail, const std::function<void()>& job,
                  const std::function<float(std::string&)>& poll = nullptr);

    void on_setup(const Input& in);
    void on_decks(const Input& in);
    void on_review(const Input& in);
    void on_settings(const Input& in);

    void login_flow(bool custom_server);
    void sync_flow(bool automatic = false);
    bool startup_sync_due_ = false;
    bool startup_update_due_ = false;  // look for an update once the deck list is up
    int64_t update_retry_ms_ = 0;      // a failed automatic check tries again then (0: not waiting)
    int update_retries_ = 0;
    bool reveal_now_ = false;  // ZR: this card's extra sections forced open
    void sync_after_studying();
    void full_download_flow();
    void media_flow(int64_t deck_id, bool quiet);

    // the deck menu (Y): custom study, filtered decks, images
    struct MenuItem {
        std::string id, label, help;
        int value = 0, min = 0, max = 0, step = 1;  // max > 0: ◀ ▶ change value
        std::string unit, unit1;                    // "days", "day"
        bool plus = false;                          // shown as "+10"
    };
    std::vector<MenuItem> deck_menu_;
    int deck_menu_sel_ = 0, deck_menu_scroll_ = 0;
    int64_t deck_menu_deck_ = 0;
    std::string deck_menu_name_;
    Mode deck_menu_return_ = Mode::Decks;
    std::map<std::string, int> menu_values_;  // what was chosen last time
    void open_deck_menu(int64_t deck_id, Mode ret);
    void on_deck_menu(const Input& in);
    void draw_deck_menu();
    void run_deck_menu_item(const MenuItem& it);
    std::string menu_value_text(const MenuItem& it) const;
    void select_deck(int64_t id);
    void filtered_all(bool rebuild);

    // Optimise images: screen-sized copies of every image a deck's cards use,
    // made in the background with a progress bar, so studying later never
    // waits on the SD card for them
    struct OptimiseJob {
        std::atomic<int> total{-1}, done{0}, made{0}, had{0}, failed{0}, missing{0};
        std::atomic<bool> cancel{false}, finished{false};
        std::string deck;
        bool whole_deck = false;
        int64_t started_ms = 0;
    };
    std::shared_ptr<OptimiseJob> optimise_;
    int optimise_drawn_ = -2;
    void start_optimise(int64_t deck_id, const std::string& name, bool whole_deck);
    void on_optimise(const Input& in);
    void draw_optimise();
    void fetch_media(const std::vector<std::string>& names, bool quiet);
    void start_review(int64_t deck_id);
    void next_card();
    void show_answer();
    void answer(Rating r);
    void answer_now(Rating r, uint32_t millis);
    // waiting on the background threads, without stopping the main loop
    bool loading_card_ = false;  // card_ is being prepared ("Preparing…")
    bool force_present_ = false; // its preparation failed: prepare it in present_card
    bool pending_reveal_ = false;
    int pending_rating_ = -1;
    uint32_t pending_millis_ = 0;
    int64_t pending_card_ = 0;
    void undo();
    void show_message(const std::string& title, const std::string& body, Mode ret);
    void show_error(const std::string& title, const std::string& raw, Mode ret);
    void log_line(const std::string& title, const std::string& body);
    std::vector<ui::Button> review_buttons();
    int max_scroll() const;
    int64_t utc_ms();
};

}  // namespace anki
