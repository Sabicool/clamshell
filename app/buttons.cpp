#include "buttons.h"

#include "app.h"

namespace anki {

const std::vector<AssignableButton>& assignable_buttons() {
    static const std::vector<AssignableButton> b = {
        {"L", "L", K_L},     {"R", "R", K_R},         {"ZL", "ZL", K_ZL},
        {"ZR", "ZR", K_ZR},  {"LEFT", "◀", K_LEFT},  {"RIGHT", "▶", K_RIGHT},
        {"UP", "▲", K_UP},   {"DOWN", "▼", K_DOWN},
        // the ring: hold the ring button and push the circle pad (no key of their own)
        {"RING_U", "Ring ↑", 0},  {"RING_UR", "Ring ↗", 0}, {"RING_R", "Ring →", 0},  {"RING_DR", "Ring ↘", 0},
        {"RING_D", "Ring ↓", 0},  {"RING_DL", "Ring ↙", 0}, {"RING_L", "Ring ←", 0},  {"RING_UL", "Ring ↖", 0},
    };
    return b;
}

const char* const RING_IDS[8] = {"RING_U", "RING_UR", "RING_R", "RING_DR", "RING_D", "RING_DL", "RING_L", "RING_UL"};

const std::vector<std::string>& ring_button_choices() {
    static const std::vector<std::string> c = {"ZR", "ZL", "R", "L", "none"};
    return c;
}

static const char* FLAG_NAMES[] = {"red", "orange", "green", "blue", "pink", "turquoise", "purple"};

const std::vector<std::string>& button_actions() {
    static const std::vector<std::string> list = [] {
        std::vector<std::string> v = {"none", "again", "hard", "good", "easy", "scroll_up", "scroll_down",
                                      "page_up",      "page_down", "extra",        "zoom",
                                      "undo",   "menu",         "scratchpad", "bury",        "bury_note",
                                      "suspend", "suspend_note", "mark"};
        for (int i = 1; i <= 7; i++) v.push_back("flag:" + std::to_string(i));
        v.push_back("flag:0");
        for (const char* k : {"ArrowLeft", "ArrowRight", "ArrowUp", "ArrowDown", "Space", "Enter", "Escape"})
            v.push_back(std::string("key:") + k);
        for (char c = 'A'; c <= 'Z'; c++) v.push_back(std::string("key:Key") + c);
        for (char c = '0'; c <= '9'; c++) v.push_back(std::string("key:Digit") + c);
        for (char c = '0'; c <= '9'; c++) v.push_back(std::string("key:Alt+Digit") + c);
        return v;
    }();
    return list;
}

std::string action_short_label(const std::string& a) {
    if (a.rfind("key:", 0) == 0) {
        std::string k = a.substr(4), prefix;
        if (k.rfind("Alt+", 0) == 0) {
            prefix = "Alt+";
            k = k.substr(4);
        }
        if (k == "ArrowLeft") k = "←";
        else if (k == "ArrowRight") k = "→";
        else if (k == "ArrowUp") k = "↑";
        else if (k == "ArrowDown") k = "↓";
        else if (k == "Escape") k = "Esc";
        else if (k.rfind("Key", 0) == 0 || k.rfind("Digit", 0) == 0) k = k.substr(k[0] == 'K' ? 3 : 5);
        return prefix + k;
    }
    if (a == "again" || a == "hard" || a == "good" || a == "easy") return a;
    if (a == "scroll_up" || a == "scroll_down") return "scroll";
    if (a == "page_up") return "page up";
    if (a == "page_down") return "page down";
    if (a == "extra") return "extra";
    if (a == "zoom") return "zoom";
    if (a == "scratchpad") return "scratchpad";
    if (a == "flag:0") return "no flag";
    if (a.rfind("flag:", 0) == 0) return std::string("flag ") + FLAG_NAMES[(a[5] - '1') % 7];
    if (a == "bury_note") return "bury note";
    if (a == "suspend_note") return "suspend note";
    return a == "none" ? "" : a;
}

std::string action_label(const std::string& a) {
    if (a == "none") return "Nothing";
    if (a == "again") return "Again (shows the answer first)";
    if (a == "hard") return "Hard (shows the answer first)";
    if (a == "good") return "Good (shows the answer first)";
    if (a == "easy") return "Easy (shows the answer first)";
    if (a == "scroll_up") return "Scroll up (hold)";
    if (a == "scroll_down") return "Scroll down (hold)";
    if (a == "page_up") return "Page up";
    if (a == "page_down") return "Page down";
    if (a == "extra") return "Show/hide extra sections";
    if (a == "zoom") return "Magnify";
    if (a == "undo") return "Undo";
    if (a == "menu") return "Open the More menu";
    if (a == "scratchpad") return "Scratchpad on/off";
    if (a == "bury") return "Bury card";
    if (a == "suspend") return "Suspend card";
    if (a == "mark") return "Mark/unmark note";
    if (a == "bury_note") return "Bury note";
    if (a == "suspend_note") return "Suspend note";
    if (a == "flag:0") return "Remove flag";
    if (a.rfind("flag:", 0) == 0) return std::string("Flag ") + FLAG_NAMES[(a[5] - '1') % 7];
    if (a.rfind("key:", 0) == 0) return "Card key " + action_short_label(a);
    return a;
}

// Works for Malleus out of the box: ◀ ▶ hide and reveal one-by-one clozes on
// the front, ZL sends N, which reveals on the front and opens the next resource on the back.
const ButtonMap& default_buttons() {
    static const ButtonMap m = {{"L", "page_up"},       {"R", "page_down"},          {"ZL", "key:KeyN"},
                                {"ZR", "extra"},        {"LEFT", "key:ArrowLeft"}, {"RIGHT", "key:ArrowRight"},
                                {"UP", "scroll_up"},    {"DOWN", "scroll_down"},
                                {"RING_U", "suspend"},  {"RING_UR", "mark"},       {"RING_R", "bury"},
                                {"RING_DR", "flag:1"},  {"RING_D", "undo"},        {"RING_DL", "scratchpad"},
                                {"RING_L", "extra"},    {"RING_UL", "zoom"}};
    return m;
}

// Standard is the defaults: both hands, or the right hand alone with ZR and the
// C-stick for the ring. Left hand: the D-pad rates (▶ Good, ▼ Again, ▲ Easy,
// ◀ Hard), ZL opens the ring and the circle pad scrolls and picks from it.
const std::vector<Preset>& button_presets() {
    static const std::vector<Preset> p = [] {
        std::vector<Preset> v;
        v.push_back({"standard", "Standard", "ZR", default_buttons()});
        ButtonMap left = default_buttons();
        left["UP"] = "easy";
        left["DOWN"] = "again";
        left["LEFT"] = "hard";
        left["RIGHT"] = "good";
        left["L"] = "extra";  // ZR's job, which the left hand can't reach
        v.push_back({"left", "Left hand", "ZL", left});
        return v;
    }();
    return p;
}

}  // namespace anki
