#include "errors.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>

static std::string lower(std::string s) {
    for (auto& c : s) c = (char)tolower((unsigned char)c);
    return s;
}

static bool has(const std::string& hay, const char* needle) { return hay.find(needle) != std::string::npos; }

std::string server_host(const std::string& endpoint) {
    std::string h = endpoint;
    size_t p = h.find("://");
    if (p != std::string::npos) h = h.substr(p + 3);
    return h.substr(0, h.find('/'));
}

static bool is_ankiweb(const std::string& endpoint) {
    std::string h = lower(server_host(endpoint));
    h = h.substr(0, h.find(':'));
    return h == "ankiweb.net" || (h.size() > 12 && h.compare(h.size() - 12, 12, ".ankiweb.net") == 0);
}

// "Transport error (code=7)" -> 7; -1000 if absent
static int transport_code(const std::string& s) {
    size_t p = s.find("(code=");
    if (p == std::string::npos) return -1000;
    return atoi(s.c_str() + p + 6);
}

// "HTTP error status 404" / "server returned HTTP 404" -> 404; 0 if absent
static int http_status(const std::string& s) {
    for (const char* key : {"http error status ", "server returned http "}) {
        size_t p = s.find(key);
        if (p != std::string::npos) return atoi(s.c_str() + p + strlen(key));
    }
    return 0;
}

std::string plain_error(const std::string& raw, const std::string& endpoint) {
    const std::string s = lower(raw);
    const bool web = is_ankiweb(endpoint);
    const std::string where = web ? "AnkiWeb" : server_host(endpoint);
    const std::string check_wifi = "Check the 3DS is connected to Wi-Fi.";
    const int code = transport_code(s);
    const int status = http_status(s);

    if (has(s, "kind: authfailed") || status == 403 || has(s, "rejected the login"))
        return web ? "AnkiWeb didn't accept that email and password. Check them and sign in again "
                     "(Settings > Sign in again)."
                   : "The sync server didn't accept that username and password. Check them and sign in again "
                     "(Settings > Sign in again).";
    if (has(s, "kind: clockincorrect") || has(s, "clock is off"))
        return "The 3DS clock is wrong, and sync servers refuse to sync when clocks are more than five minutes "
               "apart. Fix the date and time in the 3DS's System Settings, then try again.";
    if (has(s, "no configured ipv4 dns") || has(s, "dns failed") || code == 6 || has(s, "could not look up") ||
        has(s, "could not resolve") || has(s, "couldn't resolve")) {
        if (has(s, "timeout"))
            return "Couldn't look up " + where + ": the Wi-Fi network didn't answer. " + check_wifi;
        return "Couldn't find " + where + ". " +
               (web ? check_wifi : "Check the address is typed correctly (Settings > Sign in again) and the "
                                   "3DS is on Wi-Fi.");
    }
    if (code == 7 || has(s, "connection refused") || has(s, "could not connect") || has(s, "couldn't connect") || has(s, "failed to connect"))
        return web ? "Couldn't connect to AnkiWeb. " + check_wifi
                   : "Nothing answered at " + where +
                         ". Is the sync server running, and is the port number right? The 3DS and the server "
                         "need to be on the same network unless the server is public.";
    if (code == 28 || has(s, "timed out") || has(s, "timeout"))
        return where + " didn't answer in time. " + check_wifi +
               (web ? " Then try again; syncing picks up where it left off."
                    : " If it is, check the sync server is running.");
    if (code == 35 || code == 60 || code == 51 || code == 58 || has(s, "tls") || has(s, "certificate") ||
        has(s, "ssl"))
        return web ? "Couldn't make a secure connection to AnkiWeb. Check the 3DS's date and time are right, "
                     "then try again."
                   : "Couldn't make a secure (https) connection to " + where +
                         ". If the server doesn't use https, sign in again with an address starting http://. "
                         "If it does, it needs a real certificate (e.g. from Let's Encrypt), and the 3DS's "
                         "date must be right.";
    if (code == 1 || code == 3 || has(s, "bad url") || has(s, "relative url") || has(s, "invalid url"))
        return "That server address isn't valid. It should look like http://192.168.1.20:8080/ "
               "(Settings > Sign in again).";
    if (status == 404 || status == 405)
        return where + " answered, but isn't an Anki sync server at that address. Check the address in "
                       "Settings > Sign in again (it usually ends in a port number and /, with nothing after).";
    if (status >= 500)
        return where + " had a problem on its side (error " + std::to_string(status) +
               "). Try again in a few minutes.";
    if (has(s, "kind: clienttooold"))
        return where + " says this version of Clamshell is too old for it. Update Clamshell.";
    if (has(s, "kind: offline") || has(s, "connection lost") || has(s, "connection closed") ||
        code == 52 || code == 55 || code == 56)
        return "The connection to " + where + " dropped. " + check_wifi + " Then try again.";
    return raw;
}

bool normalise_server_url(const std::string& typed, std::string& url, std::string& why) {
    std::string t = typed;
    t.erase(std::remove_if(t.begin(), t.end(), [](unsigned char c) { return isspace(c); }), t.end());
    std::string l = lower(t);
    if (l.empty() || l == "http://" || l == "https://") {
        why = "Type the sync server's address, e.g. http://192.168.1.20:8080/";
        return false;
    }
    size_t scheme = l.find("://");
    if (scheme == std::string::npos) {
        t = "http://" + t;
        l = "http://" + l;
    } else if (l.compare(0, scheme, "http") != 0 && l.compare(0, scheme, "https") != 0) {
        why = "The address should start with http:// or https://, e.g. http://192.168.1.20:8080/";
        return false;
    }
    std::string hostport = server_host(t);
    std::string host = hostport.substr(0, hostport.rfind(':') == std::string::npos ? hostport.size()
                                                                                   : hostport.rfind(':'));
    if (host.empty() || host.find_first_of("@\\") != std::string::npos) {
        why = "That doesn't look like a server address. It should look like http://192.168.1.20:8080/";
        return false;
    }
    size_t colon = hostport.rfind(':');
    if (colon != std::string::npos) {
        std::string port = hostport.substr(colon + 1);
        if (port.empty() || port.size() > 5 || !std::all_of(port.begin(), port.end(), ::isdigit) ||
            atoi(port.c_str()) > 65535) {
            why = "The port number after the colon (\"" + port + "\") isn't valid. Anki's sync server "
                  "usually uses 8080, e.g. http://192.168.1.20:8080/";
            return false;
        }
    }
    if (t.back() != '/') t += '/';
    url = t;
    return true;
}
