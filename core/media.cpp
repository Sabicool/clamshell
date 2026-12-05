#include "media.h"
#include "media_path.h"

#include <dirent.h>
#include <sys/stat.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

#include "nlohmann/json.hpp"

using json = nlohmann::json;

namespace anki {

namespace {

std::string html_unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '&') {
            static const std::pair<const char*, char> ents[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'},
                                                                {"&quot;", '"'}, {"&#39;", '\''}};
            bool hit = false;
            for (auto& [e, c] : ents)
                if (s.compare(i, strlen(e), e) == 0) {
                    out += c;
                    i += strlen(e) - 1;
                    hit = true;
                    break;
                }
            if (!hit) out += s[i];
        } else {
            out += s[i];
        }
    }
    return out;
}

std::string url_decode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            out += (char)std::stoi(s.substr(i + 1, 2), nullptr, 16);
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

void scan_field(const std::string& f, std::set<std::string>& out) {
    // <img src="...">, <source src>, [sound:...], url(...) in style attributes
    size_t p = 0;
    while ((p = f.find("src=", p)) != std::string::npos) {
        size_t q = p + 4;
        if (q >= f.size()) break;
        char quote = f[q];
        size_t st = (quote == '"' || quote == '\'') ? q + 1 : q;
        size_t en = (quote == '"' || quote == '\'') ? f.find(quote, st) : f.find_first_of(" >", st);
        if (en == std::string::npos) break;
        std::string name = url_decode(html_unescape(f.substr(st, en - st)));
        if (!name.empty() && name.find("://") == std::string::npos && name.find('/') == std::string::npos)
            out.insert(name);
        p = en;
    }
    p = 0;
    while ((p = f.find("[sound:", p)) != std::string::npos) {
        size_t e = f.find(']', p);
        if (e == std::string::npos) break;
        // sounds aren't played on the 3DS yet; skip downloading them
        p = e;
    }
}

uint32_t rd32(const std::string& z, size_t o) {
    return (uint32_t)(uint8_t)z[o] | ((uint32_t)(uint8_t)z[o + 1] << 8) | ((uint32_t)(uint8_t)z[o + 2] << 16) |
           ((uint32_t)(uint8_t)z[o + 3] << 24);
}
uint16_t rd16(const std::string& z, size_t o) { return (uint16_t)((uint8_t)z[o] | ((uint8_t)z[o + 1] << 8)); }

}  // namespace

namespace {
std::string id_list(const std::vector<int64_t>& v) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++) out += (i ? "," : "") + std::to_string(v[i]);
    return out;
}

std::vector<std::string> missing_in_notes(Collection& col, const std::string& sql, const std::string& media_dir);
}  // namespace

std::vector<std::string> missing_media_for_deck(Collection& col, int64_t deck_id, const std::string& media_dir) {
    std::string ids = id_list(col.child_deck_ids(deck_id));
    return missing_in_notes(col,
                            "select flds from notes where id in (select nid from cards where did in (" + ids +
                                ") or odid in (" + ids + "))",
                            media_dir);
}

std::vector<std::string> missing_media_for_cards(Collection& col, const std::vector<int64_t>& card_ids,
                                                 const std::string& media_dir) {
    if (card_ids.empty()) return {};
    return missing_in_notes(
        col, "select flds from notes where id in (select nid from cards where id in (" + id_list(card_ids) + "))",
        media_dir);
}

// Every file name in the media folder: its subfolders, and the flat folder older
// versions used. (A 3DS may not list all of a very large flat folder; those files
// then count as missing and are fetched again into a subfolder, where it can read them.)
static std::set<std::string> present_media(const std::string& media_dir) {
    std::set<std::string> present;
    if (DIR* d = opendir(media_dir.c_str())) {
        while (dirent* e = readdir(d)) present.insert(e->d_name);
        closedir(d);
    }
    for (int i = 0; i < 256; i++) {
        char sub[4];
        snprintf(sub, sizeof sub, "%02x", i);
        if (DIR* d = opendir((media_dir + "/" + sub).c_str())) {
            while (dirent* e = readdir(d)) present.insert(e->d_name);
            closedir(d);
        }
    }
    return present;
}

// Names already seen on the card, per media folder, so a deck opened again checks
// only what's new. (A file deleted behind the app's back stays "present" until it
// restarts; media sync only deletes files nothing refers to.)
static std::mutex g_known_mutex;
static std::map<std::string, std::set<std::string>> g_known_present;

std::vector<std::string> missing_files(const std::vector<std::string>& names, const std::string& media_dir) {
    std::set<std::string> known;
    {
        std::lock_guard<std::mutex> l(g_known_mutex);
        known = g_known_present[media_dir];
    }
    std::vector<std::string> unknown;
    for (auto& n : names)
        if (!known.count(n)) unknown.push_back(n);
    std::vector<std::string> out, found;
    if (unknown.size() > 1500) {
        // most of a deck: listing all 256 subfolders (about 20 s on a 3DS for 30,000
        // files) beats looking for each name
        std::set<std::string> present = present_media(media_dir);
        for (auto& n : unknown) (present.count(n) ? found : out).push_back(n);
    } else {
        // A few hundred names (today's cards): look for each in its subfolder, a
        // folder of a hundred or so entries. The flat folder older versions used is
        // listed once, and is small once tools/shard_media.py has emptied it.
        std::set<std::string> flat;
        if (DIR* d = opendir(media_dir.c_str())) {
            while (dirent* e = readdir(d)) flat.insert(e->d_name);
            closedir(d);
        }
        struct stat st;
        for (auto& n : unknown) {
            bool here = flat.count(n) || stat(media_write_path(media_dir, n).c_str(), &st) == 0;
            (here ? found : out).push_back(n);
        }
    }
    std::lock_guard<std::mutex> l(g_known_mutex);
    g_known_present[media_dir].insert(found.begin(), found.end());
    return out;
}

namespace {
std::vector<std::string> missing_in_notes(Collection& col, const std::string& sql, const std::string& media_dir) {
    std::set<std::string> names;
    Stmt s(col.db(), sql.c_str());
    while (s.step()) scan_field(s.text(0), names);
    // one directory listing instead of a stat per reference: SD card stats are slow
    // on the 3DS and Malleus-sized decks reference thousands of images
    std::set<std::string> present = present_media(media_dir);
    std::vector<std::string> out;
    for (auto& n : names)
        if (!present.count(n)) out.push_back(n);
    return out;
}
}  // namespace

bool extract_media_zip(const std::string& z, const std::string& media_dir, int& extracted, std::string& err) {
    extracted = 0;
    // End of central directory
    if (z.size() < 22) {
        err = "media zip too short";
        return false;
    }
    size_t eocd = std::string::npos;
    for (size_t i = z.size() - 22 + 1; i-- > 0;) {
        if (rd32(z, i) == 0x06054b50) {
            eocd = i;
            break;
        }
        if (z.size() - i > 70000) break;
    }
    if (eocd == std::string::npos) {
        err = "media zip has no directory";
        return false;
    }
    uint16_t count = rd16(z, eocd + 10);
    size_t cd = rd32(z, eocd + 16);
    struct Entry {
        std::string name;
        size_t offset, size;
        uint16_t method;
    };
    std::vector<Entry> entries;
    for (uint16_t i = 0; i < count; i++) {
        if (cd + 46 > z.size() || rd32(z, cd) != 0x02014b50) {
            err = "bad media zip directory";
            return false;
        }
        Entry e;
        e.method = rd16(z, cd + 10);
        e.size = rd32(z, cd + 20);
        uint16_t nlen = rd16(z, cd + 28), xlen = rd16(z, cd + 30), clen = rd16(z, cd + 32);
        size_t local = rd32(z, cd + 42);
        e.name = z.substr(cd + 46, nlen);
        if (local + 30 > z.size()) {
            err = "bad media zip entry";
            return false;
        }
        e.offset = local + 30 + rd16(z, local + 26) + rd16(z, local + 28);
        entries.push_back(e);
        cd += 46 + nlen + xlen + clen;
    }
    json meta;
    for (auto& e : entries)
        if (e.name == "_meta") meta = json::parse(z.substr(e.offset, e.size), nullptr, false);
    if (!meta.is_object()) {
        err = "media zip missing _meta";
        return false;
    }
    for (auto& e : entries) {
        if (e.name == "_meta") continue;
        if (e.method != 0) {
            err = "compressed media zips aren't supported";
            return false;
        }
        auto it = meta.find(e.name);
        if (it == meta.end() || !it->is_string()) continue;
        std::string real = it->get<std::string>();
        if (real.find('/') != std::string::npos || real.find('\\') != std::string::npos || real == ".." ) continue;
        std::string path = media_write_path(media_dir, real);
        mkdir((media_dir + "/" + media_subfolder(real)).c_str(), 0755);
        // write then rename, so a half-written file never looks downloaded
        std::string tmp = media_dir + "/.partial";
        FILE* f = fopen(tmp.c_str(), "wb");
        if (!f) {
            err = "can't write " + path;
            return false;
        }
        bool ok = fwrite(z.data() + e.offset, 1, e.size, f) == e.size;
        ok = fclose(f) == 0 && ok;
        std::remove(path.c_str());
        if (!ok || std::rename(tmp.c_str(), path.c_str()) != 0) {
            std::remove(tmp.c_str());
            err = "can't write " + path + " (SD card full?)";
            return false;
        }
        extracted++;
    }
    return true;
}

bool download_media(SyncClient& client, const std::vector<std::string>& names, const std::string& media_dir,
                    MediaDownloadResult& result, std::string& err, const std::function<void(int, int)>& progress) {
    result = MediaDownloadResult();
    result.requested = (int)names.size();
    mkdir(media_dir.c_str(), 0755);
    std::string out;
    json begin = {{"v", client.client_version}};
    if (!client.request_path("msync/begin", begin.dump(), out, err)) return false;
    for (size_t i = 0; i < names.size(); i += 25) {
        json files = json::array();
        for (size_t j = i; j < names.size() && j < i + 25; j++) files.push_back(names[j]);
        json req = {{"files", files}};
        int status = 0;
        if (client.request_path("msync/downloadFiles", req.dump(), out, err, &status)) {
            int n = 0;
            if (!extract_media_zip(out, media_dir, n, err)) return false;
            result.downloaded += n;
        } else if (status >= 400 && status < 500) {
            // Some file in the batch isn't on the server: fetch one at a time, skipping missing ones.
            err.clear();
            for (auto& name : files) {
                json one = {{"files", json::array({name})}};
                int st = 0;
                if (client.request_path("msync/downloadFiles", one.dump(), out, err, &st)) {
                    int n = 0;
                    if (!extract_media_zip(out, media_dir, n, err)) return false;
                    result.downloaded += n;
                } else if (st >= 400 && st < 500) {
                    result.unavailable++;
                    err.clear();
                } else {
                    return false;
                }
            }
        } else {
            return false;
        }
        if (progress) progress((int)std::min(names.size(), i + 25), (int)names.size());
    }
    return true;
}

}  // namespace anki
