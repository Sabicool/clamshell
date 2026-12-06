#include "mathlite.h"

#include <cctype>
#include <cstring>
#include <algorithm>
#include <map>
#include <vector>

namespace anki {

namespace {

const std::map<std::string, std::string>& symbols() {
    static const std::map<std::string, std::string> m = {
        // Greek
        {"alpha", "α"}, {"beta", "β"}, {"gamma", "γ"}, {"delta", "δ"}, {"epsilon", "ε"}, {"varepsilon", "ε"},
        {"zeta", "ζ"}, {"eta", "η"}, {"theta", "θ"}, {"vartheta", "ϑ"}, {"iota", "ι"}, {"kappa", "κ"},
        {"lambda", "λ"}, {"mu", "μ"}, {"nu", "ν"}, {"xi", "ξ"}, {"pi", "π"}, {"rho", "ρ"}, {"sigma", "σ"},
        {"tau", "τ"}, {"upsilon", "υ"}, {"phi", "φ"}, {"varphi", "φ"}, {"chi", "χ"}, {"psi", "ψ"},
        {"omega", "ω"}, {"Gamma", "Γ"}, {"Delta", "Δ"}, {"Theta", "Θ"}, {"Lambda", "Λ"}, {"Xi", "Ξ"},
        {"Pi", "Π"}, {"Sigma", "Σ"}, {"Phi", "Φ"}, {"Psi", "Ψ"}, {"Omega", "Ω"},
        // relations and operators
        {"ge", "≥"}, {"geq", "≥"}, {"geqslant", "≥"}, {"le", "≤"}, {"leq", "≤"}, {"leqslant", "≤"},
        {"neq", "≠"}, {"ne", "≠"}, {"approx", "≈"}, {"sim", "∼"}, {"simeq", "≃"}, {"equiv", "≡"},
        {"propto", "∝"}, {"pm", "±"}, {"mp", "∓"}, {"times", "×"}, {"div", "÷"}, {"cdot", "·"},
        {"cdots", "⋯"}, {"ldots", "…"}, {"dots", "…"}, {"infty", "∞"}, {"partial", "∂"}, {"nabla", "∇"},
        {"sum", "∑"}, {"prod", "∏"}, {"int", "∫"}, {"oint", "∮"}, {"ll", "≪"}, {"gg", "≫"},
        {"gt", ">"}, {"lt", "<"}, {"in", "∈"}, {"notin", "∉"}, {"subset", "⊂"}, {"cup", "∪"}, {"cap", "∩"},
        {"forall", "∀"}, {"exists", "∃"}, {"neg", "¬"}, {"land", "∧"}, {"lor", "∨"}, {"emptyset", "∅"},
        {"degree", "°"}, {"circ", "°"}, {"prime", "′"}, {"star", "⋆"}, {"ast", "∗"}, {"bullet", "•"},
        {"therefore", "∴"}, {"because", "∵"}, {"angle", "∠"}, {"perp", "⊥"}, {"parallel", "∥"},
        // arrows
        {"to", "→"}, {"rightarrow", "→"}, {"leftarrow", "←"}, {"gets", "←"}, {"leftrightarrow", "↔"},
        {"Rightarrow", "⇒"}, {"Leftarrow", "⇐"}, {"Leftrightarrow", "⇔"}, {"implies", "⇒"}, {"iff", "⇔"},
        {"uparrow", "↑"}, {"downarrow", "↓"}, {"updownarrow", "↕"}, {"rightleftharpoons", "⇌"},
        {"longrightarrow", "⟶"}, {"mapsto", "↦"}, {"uparrow", "↑"},
        // spacing and misc
        {",", " "}, {";", " "}, {":", " "}, {"!", ""}, {"quad", "  "}, {"qquad", "    "}, {" ", " "},
        {"%", "%"}, {"$", "$"}, {"#", "#"}, {"&", "&amp;"}, {"{", "{"}, {"}", "}"}, {"_", "_"},
        {"left", ""}, {"right", ""}, {"big", ""}, {"Big", ""}, {"bigg", ""}, {"Bigg", ""},
        {"displaystyle", ""}, {"textstyle", ""}, {"limits", ""}, {"nolimits", ""},
        {"rm", ""}, {"it", ""}, {"sf", ""}, {"tt", ""}, {"cal", ""}, {"scriptstyle", ""}, {"normalsize", ""},
        {"log", "log"}, {"ln", "ln"}, {"exp", "exp"}, {"sin", "sin"}, {"cos", "cos"}, {"tan", "tan"},
        {"max", "max"}, {"min", "min"}, {"lim", "lim"}, {"det", "det"},
        {"langle", "⟨"}, {"rangle", "⟩"}, {"lceil", "⌈"}, {"rceil", "⌉"}, {"lfloor", "⌊"}, {"rfloor", "⌋"},
        {"uparrow", "↑"}, {"backslash", "\\"}, {"vert", "|"}, {"|", "‖"}, {"mid", "|"},
    };
    return m;
}

std::string escape(char c) {
    switch (c) {
        case '<': return "&lt;";
        case '>': return "&gt;";
        case '&': return "&amp;";
        default: return std::string(1, c);
    }
}

// Spacing as MathJax gives it: relations get a wider gap than binary operators.
const char* const REL_SP = "\u2004";  // three-per-em
const char* const BIN_SP = "\u2005";  // four-per-em
const char* const BREAK = "\x01";       // where a formula may wrap (render_mathjax splits there)

bool is_relation(const std::string& name) {
    static const char* r[] = {"ge", "geq", "geqslant", "le", "leq", "leqslant", "neq", "ne", "approx", "sim",
                              "simeq", "equiv", "propto", "ll", "gg", "gt", "lt", "in", "notin", "subset",
                              "to", "rightarrow", "leftarrow", "gets", "leftrightarrow", "Rightarrow",
                              "Leftarrow", "Leftrightarrow", "implies", "iff", "rightleftharpoons",
                              "longrightarrow", "mapsto", "perp", "parallel", "mid"};
    for (const char* x : r)
        if (name == x) return true;
    return false;
}

bool is_binary(const std::string& name) {
    static const char* b[] = {"pm", "mp", "times", "div", "cdot", "cup", "cap", "land", "lor", "ast", "star", "circ"};
    for (const char* x : b)
        if (name == x) return true;
    return false;
}

class Parser {
public:
    explicit Parser(const std::string& s, int nest = 0) : s_(s), nest_(nest) {}
    std::string parse_all() {
        std::string out;
        while (i_ < s_.size()) out += parse_atom(true);
        return out;
    }

private:
    const std::string& s_;
    int nest_ = 0;  // inside braces, a command's arguments or a cell: no line breaks there
    size_t i_ = 0;

    void skip_ws() {
        while (i_ < s_.size() && isspace((unsigned char)s_[i_])) i_++;
    }

    // A braced group or a single token.
    std::string parse_arg() {
        skip_ws();
        if (i_ >= s_.size()) return "";
        nest_++;
        std::string out;
        if (s_[i_] == '{') {
            i_++;
            prev_operand_ = false;  // a group starts afresh: {-b} is a sign
            // spaces before the closing brace are allowed: {\ce{CO2} }
            for (skip_ws(); i_ < s_.size() && s_[i_] != '}'; skip_ws()) out += parse_atom(true);
            if (i_ < s_.size()) i_++;
        } else {
            out = parse_atom(false);
        }
        nest_--;
        return out;
    }

    std::string raw_group() {
        skip_ws();
        if (i_ >= s_.size() || s_[i_] != '{') return "";
        int depth = 0;
        size_t start = ++i_;
        while (i_ < s_.size()) {
            if (s_[i_] == '{') depth++;
            else if (s_[i_] == '}') {
                if (depth == 0) break;
                depth--;
            }
            i_++;
        }
        std::string r = s_.substr(start, i_ - start);
        if (i_ < s_.size()) i_++;
        return r;
    }

    bool prev_operand_ = false;
    int script_ = 0;  // inside ^{} or _{}: operators stay tight  // for telling binary minus from a leading one

    std::string parse_atom(bool allow_scripts) {
        bool was_operand = prev_operand_;
        prev_operand_ = true;
        std::string base = parse_primary(was_operand);
        if (!allow_scripts) return base;
        while (i_ < s_.size() && (s_[i_] == '^' || s_[i_] == '_')) {
            char k = s_[i_++];
            script_++;
            std::string arg = parse_arg();
            script_--;
            if (k == '^') {
                if (arg == "′" || arg == "\\prime") base += "′";
                else base += "<sup>" + arg + "</sup>";
            } else {
                base += "<sub>" + arg + "</sub>";
            }
        }
        return base;
    }

    std::string chem(const std::string& t) {
        // \ce{H2O}, \ce{Na+}, \ce{SO4^2-}, \ce{A -> B}
        std::string out;
        for (size_t k = 0; k < t.size(); k++) {
            char c = t[k];
            if (c == '\\') {  // \rm{a}, \text{..}, \alpha inside \ce
                size_t j = k + 1;
                std::string cmd;
                while (j < t.size() && isalpha((unsigned char)t[j])) cmd += t[j++];
                if (cmd.empty()) {
                    if (j < t.size()) out += escape(t[j]);
                    k = j;
                    continue;
                }
                auto sym = symbols().find(cmd);
                if (sym != symbols().end() && !sym->second.empty()) out += sym->second;
                k = j - 1;
                continue;  // font commands vanish; their {group} is read as plain text below
            }
            if (c == '{' || c == '}') continue;
            if (t.compare(k, 2, "->") == 0) { out += " → "; k++; continue; }
            if (t.compare(k, 3, "<=>") == 0) { out += " ⇌ "; k += 2; continue; }
            if (isdigit((unsigned char)c) && k > 0 && (isalpha((unsigned char)t[k - 1]) || t[k - 1] == ')' || t[k - 1] == ']')) {
                std::string d;
                while (k < t.size() && isdigit((unsigned char)t[k])) d += t[k++];
                k--;
                out += "<sub>" + d + "</sub>";
                continue;
            }
            if (c == '^') {
                std::string sup;
                k++;
                if (k < t.size() && t[k] == '{') {
                    k++;
                    while (k < t.size() && t[k] != '}') sup += t[k++];
                } else {
                    while (k < t.size() && (isdigit((unsigned char)t[k]) || t[k] == '+' || t[k] == '-')) sup += t[k++];
                    k--;
                }
                out += "<sup>" + sup + "</sup>";
                continue;
            }
            if ((c == '+' || c == '-') && k > 0 && isalnum((unsigned char)t[k - 1]) &&
                (k + 1 == t.size() || t[k + 1] == ' ' || t[k + 1] == ']' || t[k + 1] == ')')) {
                out += std::string("<sup>") + (c == '-' ? "−" : "+") + "</sup>";
                continue;
            }
            out += escape(c);
        }
        return out;
    }

    // \begin{pmatrix} a & b \\ c & d \end{pmatrix} and friends, as a small table
    std::string table_env(const std::string& env) {
        if (env == "array") raw_group();  // column spec {cc}
        std::string end = "\\end{" + env + "}";
        size_t stop = s_.find(end, i_);
        if (stop == std::string::npos) stop = s_.size();
        std::string body = s_.substr(i_, stop - i_);
        i_ = std::min(s_.size(), stop + end.size());
        // split rows on \\ and cells on &, outside braces
        std::vector<std::vector<std::string>> rows(1, std::vector<std::string>(1));
        int depth = 0;
        for (size_t k = 0; k < body.size(); k++) {
            char c = body[k];
            if (c == '{') depth++;
            if (c == '}') depth--;
            if (depth == 0 && c == '\\' && k + 1 < body.size() && body[k + 1] == '\\') {
                rows.push_back(std::vector<std::string>(1));
                k++;
                continue;
            }
            if (depth == 0 && c == '&' && (k == 0 || body[k - 1] != '\\')) {
                rows.back().push_back("");
                continue;
            }
            rows.back().back() += c;
        }
        while (rows.size() > 1 && rows.back().size() == 1 && rows.back()[0].find_first_not_of(" \t\n") == std::string::npos)
            rows.pop_back();
        bool left_align = env == "cases" || env == "aligned";
        int n = (int)rows.size();
        const char *lf = "", *rf = "";
        if (env == "pmatrix") lf = "(", rf = ")";
        if (env == "bmatrix") lf = "[", rf = "]";
        if (env == "Bmatrix") lf = "{", rf = "}";
        if (env == "cases") lf = "{";
        if (env == "vmatrix") lf = "|", rf = "|";
        auto fence = [n](const char* ch) {
            return "<td class=\"mjx-fence\" rowspan=\"" + std::to_string(n) + "\" style=\"font-size:" +
                   std::to_string(100 + 90 * (n - 1)) + "%\">" + ch + "</td>";
        };
        std::string t = "<table class=\"mjx-mat\">";
        for (size_t ri = 0; ri < rows.size(); ri++) {
            auto& r = rows[ri];
            t += "<tr>";
            if (ri == 0 && *lf) t += fence(lf);
            for (size_t ci = 0; ci < r.size(); ci++) {
                Parser cell(r[ci], 1);  // a cell never wraps
                const char* cls = env == "aligned" ? (ci % 2 ? "mjx-cell mjx-l" : "mjx-cell mjx-r")
                                  : left_align     ? "mjx-cell mjx-l"
                                                   : "mjx-cell";
                t += std::string("<td class=\"") + cls + "\">" + cell.parse_all() + "</td>";
            }
            if (ri == 0 && *rf) t += fence(rf);
            t += "</tr>";
        }
        t += "</table>";
        prev_operand_ = true;
        return t;
    }

    // Wraps an operator in spaces when something comes before it (else it's a sign: -b)
    std::string op(const std::string& sym, bool relation, bool was_operand) {
        prev_operand_ = false;
        if (script_ || (!relation && !was_operand)) return sym;
        const char* sp = relation ? REL_SP : BIN_SP;
        // a line may break after a relation at the top level, as KaTeX allows
        return sp + sym + sp + (relation && nest_ == 0 ? BREAK : "");
    }

    std::string parse_primary(bool was_operand = true) {
        skip_ws();
        if (i_ >= s_.size()) return "";
        char c = s_[i_];
        if (c == '{') {
            return parse_arg();
        }
        if (c == '}') {  // stray
            i_++;
            return "";
        }
        if (c != '\\') {
            i_++;
            if (c == '-') return op("−", false, was_operand);
            if (c == '+') return op("+", false, was_operand);
            if (c == '=') return op("=", true, was_operand);
            if (c == '<') return op("&lt;", true, was_operand);
            if (c == '>') return op("&gt;", true, was_operand);
            if (c == '(' || c == '[') prev_operand_ = false;
            if (c == '*') return "∗";
            if (c == '~') return " ";
            if (c == '&') return " ";  // alignment point (align, matrix); \& is a literal
            if (isalpha((unsigned char)c)) return std::string("<i>") + c + "</i>";
            return escape(c);
        }
        // command
        i_++;
        std::string name;
        if (i_ < s_.size() && !isalpha((unsigned char)s_[i_])) {
            name = std::string(1, s_[i_++]);
        } else {
            while (i_ < s_.size() && isalpha((unsigned char)s_[i_])) name += s_[i_++];
        }
        if (name == "frac" || name == "dfrac" || name == "tfrac") {
            std::string a = parse_arg(), b = parse_arg();
            // stacked: numerator over a rule over denominator; \dfrac stays full size
            std::string cls = name == "dfrac" ? "mjx-frac mjx-dfrac" : "mjx-frac";
            return "<span class=\"" + cls + "\"><span class=\"mjx-row\"><span class=\"mjx-num\">" + a +
                   "</span></span><span class=\"mjx-row\"><span class=\"mjx-den\">" + b + "</span></span></span>";
        }
        if (name == "underset" || name == "overset" || name == "stackrel") {
            // \underset{below}{base}: the base with a small label under (or over) it
            std::string label = parse_arg(), base = parse_arg();
            std::string lab = "<span class=\"mjx-row\"><span class=\"mjx-lab\">" + label + "</span></span>";
            std::string bas = "<span class=\"mjx-row\"><span class=\"mjx-base\">" + base + "</span></span>";
            return "<span class=\"mjx-stack\">" + (name == "underset" ? bas + lab : lab + bas) + "</span>";
        }
        if (name == "underbrace" || name == "overbrace") return parse_arg();
        if (name == "substack") return parse_arg();  // its \\ become line breaks
        if (name == "sqrt") {
            skip_ws();
            std::string idx;
            if (i_ < s_.size() && s_[i_] == '[') {
                size_t e = s_.find(']', i_);
                if (e != std::string::npos) {
                    idx = s_.substr(i_ + 1, e - i_ - 1);
                    i_ = e + 1;
                }
            }
            std::string a = parse_arg();
            return (idx.empty() ? "" : "<sup>" + idx + "</sup>") + "√<span style=\"border-top:1px solid\">" + a + "</span>";
        }
        if (name == "text" || name == "textrm" || name == "mathrm" || name == "operatorname" || name == "mbox" ||
            name == "textit" || name == "mathit") {
            std::string t = raw_group();
            std::string out;
            for (char ch : t) out += escape(ch);
            return name == "textit" || name == "mathit" ? "<i>" + out + "</i>" : out;
        }
        if (name == "mathbf" || name == "textbf" || name == "boldsymbol" || name == "bf") return "<b>" + parse_arg() + "</b>";
        if (name == "underline") return "<u>" + parse_arg() + "</u>";
        if (name == "overline" || name == "bar") return "<span style=\"border-top:1px solid\">" + parse_arg() + "</span>";
        if (name == "hat") return parse_arg() + "̂";
        if (name == "vec") return parse_arg() + "⃗";
        if (name == "dot") return parse_arg() + "̇";
        if (name == "ce" || name == "pu") return chem(raw_group());
        if (name == "color" || name == "textcolor") {
            std::string col = raw_group();
            return "<span style=\"color:" + col + "\">" + parse_arg() + "</span>";
        }
        if (name == "begin") {
            std::string env = raw_group();
            if (env == "matrix" || env == "pmatrix" || env == "bmatrix" || env == "Bmatrix" || env == "vmatrix" ||
                env == "smallmatrix" || env == "cases" || env == "array" || env == "aligned" ||
                env == "gathered")
                return table_env(env);
            return "";  // align, equation...: rows already break at \\, & is a gap
        }
        if (name == "end") {
            raw_group();
            return "";
        }
        if (name == "\\") return "<br>";
        auto it = symbols().find(name);
        if (it != symbols().end()) {
            if (is_relation(name)) return op(it->second, true, was_operand);
            if (is_binary(name)) return op(it->second, false, was_operand);
            if (name == "left" || name == "big" || name == "Big" || name == "bigg" || name == "Bigg")
                prev_operand_ = false;
            return it->second;
        }
        return "\\" + name;  // unknown: show the source
    }
};

}  // namespace

std::string tex_to_html(const std::string& tex) {
    // MathJax input in Anki fields is HTML-escaped (&lt; etc.) and may contain <br>.
    std::string t;
    for (size_t i = 0; i < tex.size(); i++) {
        if (tex.compare(i, 4, "&lt;") == 0) { t += '<'; i += 3; }
        else if (tex.compare(i, 4, "&gt;") == 0) { t += '>'; i += 3; }
        else if (tex.compare(i, 5, "&amp;") == 0) { t += '&'; i += 4; }
        else if (tex.compare(i, 6, "&nbsp;") == 0) { t += ' '; i += 5; }
        else if (tex[i] == '<') {
            size_t e = tex.find('>', i);
            if (e == std::string::npos) break;
            i = e;
        } else t += tex[i];
    }
    Parser p(t);
    // each piece is one unbreakable box (see .mjx), so a line breaks only between them
    std::string body = p.parse_all(), out;
    size_t a = 0;
    for (size_t b; (b = body.find(BREAK, a)) != std::string::npos; a = b + 1)
        if (b > a) out += "<span class=\"mjx\">" + body.substr(a, b - a) + "</span>";
    if (a < body.size() || out.empty()) out += "<span class=\"mjx\">" + body.substr(a) + "</span>";
    return out;
}

std::string render_mathjax_in_html(const std::string& html) {
    // Only text between tags is rewritten; attribute values (e.g. data-cloze)
    // must keep their TeX untouched.
    std::string out;
    size_t i = 0;
    while (i < html.size()) {
        if (html.compare(i, 4, "<!--") == 0) {
            // a comment runs to "-->": its text isn't attributes, and an
            // apostrophe in it ("aren't" in Malleus's settings notes) must not
            // start a quote that hides the card's maths
            size_t e = html.find("-->", i + 4);
            size_t stop = e == std::string::npos ? html.size() : e + 3;
            out += html.substr(i, stop - i);
            i = stop;
            continue;
        }
        if (html[i] == '<') {
            // end of the tag, ignoring '>' inside quoted attribute values
            size_t e = std::string::npos;
            char quote = 0;
            for (size_t j = i + 1; j < html.size(); j++) {
                char c = html[j];
                if (quote) {
                    if (c == quote) quote = 0;
                } else if (c == '"' || c == '\'') {
                    quote = c;
                } else if (c == '>') {
                    e = j;
                    break;
                }
            }
            if (e == std::string::npos) {
                out += html.substr(i);
                break;
            }
            out += html.substr(i, e - i + 1);
            i = e + 1;
            continue;
        }
        // text run up to the next tag; MathJax may span tags (e.g. <br>), so
        // look for the closing delimiter anywhere after the opener
        size_t next_tag = html.find('<', i);
        size_t a = html.find("\\(", i), b = html.find("\\[", i);
        size_t start = std::min(a, b);
        if (start == std::string::npos || (next_tag != std::string::npos && start > next_tag)) {
            size_t stop = next_tag == std::string::npos ? html.size() : next_tag;
            out += html.substr(i, stop - i);
            i = stop;
            continue;
        }
        bool display = start == b;
        const char* close = display ? "\\]" : "\\)";
        size_t end = html.find(close, start + 2);
        if (end == std::string::npos) {
            out += html.substr(i);
            break;
        }
        out += html.substr(i, start - i);
        std::string inner = tex_to_html(html.substr(start + 2, end - start - 2));
        out += display ? "<div style=\"text-align:center\">" + inner + "</div>" : inner;
        i = end + 2;
    }
    return out;
}

}  // namespace anki
