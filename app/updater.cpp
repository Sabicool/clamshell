#include "updater.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <map>
#include <vector>

#include "http.h"
#include "nlohmann/json.hpp"

namespace anki {

namespace {
std::vector<int> version_parts(const std::string& v) {
    std::vector<int> parts;
    size_t i = (!v.empty() && (v[0] == 'v' || v[0] == 'V')) ? 1 : 0;
    while (i < v.size() && isdigit((unsigned char)v[i])) {
        parts.push_back(atoi(v.c_str() + i));
        while (i < v.size() && isdigit((unsigned char)v[i])) i++;
        if (i < v.size() && v[i] == '.') i++;
        else break;
    }
    return parts;
}

// A release candidate ("1.0.0-rc2") comes before its release ("1.0.0"), and
// rc2 after rc1: the number after the suffix's letters, or 0 for a bare
// suffix; no suffix ranks above every candidate.
int pre_rank(const std::string& v) {
    size_t dash = v.find('-');
    if (dash == std::string::npos) return 1 << 30;
    size_t d = v.find_first_of("0123456789", dash);
    return d == std::string::npos ? 0 : atoi(v.c_str() + d);
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
    for (size_t p = s.find(from); p != std::string::npos; p = s.find(from, p + to.size())) s.replace(p, from.size(), to);
}
}  // namespace

int compare_versions(const std::string& a, const std::string& b) {
    auto x = version_parts(a), y = version_parts(b);
    for (size_t i = 0; i < std::max(x.size(), y.size()); i++) {
        int p = i < x.size() ? x[i] : 0, q = i < y.size() ? y[i] : 0;
        if (p != q) return p < q ? -1 : 1;
    }
    int ra = pre_rank(a), rb = pre_rank(b);
    return ra == rb ? 0 : ra < rb ? -1 : 1;
}

bool is_prerelease_version(const std::string& v) {
    return compare_versions(v, "1.0.0") < 0 || v.find('-') != std::string::npos;
}

std::optional<Release> pick_update(const std::string& releases_json, const std::string& current,
                                   const std::string& asset_name) {
    auto j = nlohmann::json::parse(releases_json, nullptr, false);
    if (!j.is_array()) return std::nullopt;
    bool want_pre = is_prerelease_version(current);  // testers of a candidate get the next one
    std::optional<Release> best;
    for (auto& r : j) {
        if (!r.is_object() || r.value("draft", false)) continue;
        bool pre = r.value("prerelease", false);
        if (pre && !want_pre) continue;
        std::string tag = r.value("tag_name", "");
        if (version_parts(tag).empty() || compare_versions(tag, current) <= 0) continue;
        if (best && compare_versions(tag, best->version) <= 0) continue;
        if (!r.contains("assets") || !r["assets"].is_array()) continue;
        for (auto& a : r["assets"]) {
            if (a.value("name", "") != asset_name) continue;
            Release rel;
            rel.version = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
            rel.url = a.value("browser_download_url", "");
            rel.size = a.value("size", (size_t)0);
            rel.prerelease = pre;
            std::string body = r.contains("body") && r["body"].is_string() ? r["body"].get<std::string>() : "";
            rel.notes = plain_notes(body);
            if (!rel.url.empty()) best = rel;
            break;
        }
    }
    return best;
}

bool find_update(const std::string& current, const std::string& asset_name, std::optional<Release>& out,
                 std::string& err) {
    HttpResponse resp;
    std::map<std::string, std::string> headers = {{"Accept", "application/vnd.github+json"},
                                                  {"X-GitHub-Api-Version", "2022-11-28"}};
    if (!http_get("https://api.github.com/repos/" CLAMSHELL_REPO "/releases?per_page=15", headers, resp, err))
        return false;
    if (resp.status != 200) {
        err = "GitHub answered " + std::to_string(resp.status) +
              (resp.status == 403 || resp.status == 429 ? " (too many checks from this network: try again in an hour)"
                                                        : "");
        return false;
    }
    if (!nlohmann::json::accept(resp.body)) {
        err = "GitHub's answer couldn't be read.";
        return false;
    }
    out = pick_update(resp.body, current, asset_name);
    return true;
}

std::string plain_notes(const std::string& markdown, size_t max_chars) {
    std::string out;
    size_t start = 0;
    while (start <= markdown.size()) {
        size_t end = markdown.find('\n', start);
        if (end == std::string::npos) end = markdown.size();
        std::string line = markdown.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        // GitHub's generated footer and HTML comments say nothing on a 3DS
        if (line.rfind("**Full Changelog**", 0) == 0 || line.rfind("<!--", 0) == 0) continue;
        size_t lead = line.find_first_not_of(' ');
        if (lead == std::string::npos) {
            if (!out.empty() && out.back() != '\n') out += "\n";
            continue;
        }
        line = line.substr(lead);
        while (!line.empty() && line[0] == '#') line.erase(0, 1);
        if (line.rfind("* ", 0) == 0 || line.rfind("- ", 0) == 0) line = "• " + line.substr(2);
        // [text](url) -> text
        for (size_t p = line.find('['); p != std::string::npos; p = line.find('[', p + 1)) {
            size_t close = line.find("](", p);
            size_t paren = close == std::string::npos ? close : line.find(')', close);
            if (paren == std::string::npos) break;
            line = line.substr(0, p) + line.substr(p + 1, close - p - 1) + line.substr(paren + 1);
        }
        replace_all(line, "**", "");
        replace_all(line, "`", "");
        size_t s = line.find_first_not_of(' ');
        line = s == std::string::npos ? "" : line.substr(s);
        if (line.empty()) continue;
        out += line + "\n";
    }
    while (!out.empty() && out.back() == '\n') out.pop_back();
    if (out.size() > max_chars) {
        size_t cut = out.rfind(' ', max_chars);
        out = out.substr(0, cut == std::string::npos ? max_chars : cut) + "…";
    }
    return out;
}

}  // namespace anki
