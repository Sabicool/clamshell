// HTTP for the build on Anki's backend: requests go through the bridge's
// curl + mbedTLS transport (Alex Molina's), so the app has one TLS stack.
// Used for Clamshell's per-deck image downloads; collection sync itself
// happens inside the backend.
#ifdef CLAMSHELL_ANKI

#include <3ds.h>
#include <arpa/inet.h>
#include <curl/curl.h>

#include <algorithm>
#include <cctype>
#include <cstring>

#include "http.h"
#include "nlohmann/json.hpp"
#include "version.h"

extern "C" {
char* clamshell_call(const char* method, const char* args);
void clamshell_free(char* s);
// the bridge's DNS lookup (curl's own resolver doesn't work on a 3DS)
int probe_dns_with_context(const char* host, char ip[16], char error[160], bool (*cancelled)(void*), void* context,
                           bool allow_override);
}

namespace anki {

namespace {
const char* B64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string b64_encode(const std::string& in) {
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) | (uint8_t)in[i + 2];
        out += B64[v >> 18];
        out += B64[(v >> 12) & 63];
        out += B64[(v >> 6) & 63];
        out += B64[v & 63];
    }
    if (i < in.size()) {
        uint32_t v = (uint8_t)in[i] << 16;
        if (i + 1 < in.size()) v |= (uint8_t)in[i + 1] << 8;
        out += B64[v >> 18];
        out += B64[(v >> 12) & 63];
        out += i + 1 < in.size() ? B64[(v >> 6) & 63] : '=';
        out += '=';
    }
    return out;
}

std::string b64_decode(const std::string& in) {
    int8_t map[256];
    memset(map, -1, sizeof map);
    for (int k = 0; k < 64; k++) map[(uint8_t)B64[k]] = (int8_t)k;
    std::string out;
    out.reserve(in.size() * 3 / 4);
    uint32_t acc = 0;
    int bits = 0;
    for (char c : in) {
        int8_t d = map[(uint8_t)c];
        if (d < 0) continue;
        acc = (acc << 6) | (uint32_t)d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out += (char)((acc >> bits) & 0xFF);
        }
    }
    return out;
}
}  // namespace

bool http_post(const std::string& url, const std::map<std::string, std::string>& headers, const std::string& body,
               HttpResponse& resp, std::string& err, const HttpSink& sink, const HttpProgress&) {
    size_t scheme = url.find("://");
    if (scheme == std::string::npos) {
        err = "bad URL " + url;
        return false;
    }
    size_t path_at = url.find('/', scheme + 3);
    std::string endpoint = path_at == std::string::npos ? url + "/" : url.substr(0, path_at + 1);
    std::string path = path_at == std::string::npos ? "/" : url.substr(path_at);
    auto h = headers.find("anki-sync");
    nlohmann::json args = {{"endpoint", endpoint},
                           {"path", path},
                           {"header", h == headers.end() ? "" : h->second},
                           {"body", b64_encode(body)}};
    std::string a = args.dump();
    char* out = clamshell_call("post", a.c_str());
    auto r = nlohmann::json::parse(out ? out : "{}", nullptr, false);
    clamshell_free(out);
    if (r.is_discarded() || r.contains("error")) {
        err = r.is_discarded() ? "unreadable reply from the network layer" : r["error"].get<std::string>();
        return false;
    }
    resp.status = r.value("status", 0);
    resp.body = b64_decode(r.value("body", ""));
    if (sink) {
        if (!sink(resp.body.data(), resp.body.size())) {
            err = "cancelled";
            return false;
        }
        resp.body.clear();
    }
    return true;
}

// ---------------------------------------------------------------- GET
// For the updater: GitHub's API and release downloads. Uses the bridge's
// libcurl and mbedTLS directly. Redirects are followed by hand so each host
// is looked up with the bridge's DNS code and pinned with CURLOPT_RESOLVE,
// as the bridge does for sync.

namespace {
struct GetCtx {
    HttpResponse* resp;
    const HttpSink* sink;
    const HttpProgress* progress;
    size_t received = 0, total = 0;
    bool cancelled = false;
};

size_t get_body(char* ptr, size_t size, size_t n, void* ud) {
    GetCtx* c = (GetCtx*)ud;
    size_t len = size * n;
    // a redirect's own body isn't wanted
    if (c->resp->status >= 300 && c->resp->status < 400) return len;
    c->received += len;
    if (c->sink && *c->sink) {
        if (!(*c->sink)(ptr, len)) {
            c->cancelled = true;
            return 0;
        }
    } else {
        c->resp->body.append(ptr, len);
    }
    return len;
}

size_t get_header(char* buf, size_t size, size_t n, void* ud) {
    GetCtx* c = (GetCtx*)ud;
    std::string line(buf, size * n);
    if (line.compare(0, 5, "HTTP/") == 0) {
        size_t sp = line.find(' ');
        c->resp->status = sp == std::string::npos ? 0 : atoi(line.c_str() + sp + 1);
        c->resp->headers.clear();
        c->total = 0;
        return size * n;
    }
    size_t colon = line.find(':');
    if (colon != std::string::npos) {
        std::string k = line.substr(0, colon);
        std::transform(k.begin(), k.end(), k.begin(), [](unsigned char ch) { return (char)std::tolower(ch); });
        std::string v = line.substr(colon + 1);
        while (!v.empty() && v.front() == ' ') v.erase(0, 1);
        while (!v.empty() && (v.back() == '\r' || v.back() == '\n')) v.pop_back();
        c->resp->headers[k] = v;
        if (k == "content-length") c->total = (size_t)strtoull(v.c_str(), nullptr, 10);
    }
    return size * n;
}

int get_progress(void* ud, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    GetCtx* c = (GetCtx*)ud;
    if (c->resp->status >= 300 && c->resp->status < 400) return 0;
    if (c->progress && *c->progress && !(*c->progress)(c->received, c->total)) {
        c->cancelled = true;
        return 1;
    }
    return 0;
}

bool never_cancelled(void*) { return false; }
}  // namespace

bool http_get(const std::string& start_url, const std::map<std::string, std::string>& headers, HttpResponse& resp,
              std::string& err, const HttpSink& sink, const HttpProgress& progress) {
    std::string url = start_url;
    for (int hop = 0; hop < 6; hop++) {
        if (url.compare(0, 8, "https://") != 0) {
            err = "Updates are only fetched over HTTPS.";
            return false;
        }
        size_t host_end = url.find_first_of("/:?", 8);
        std::string host = url.substr(8, host_end == std::string::npos ? std::string::npos : host_end - 8);
        char ip[16] = {0}, dns_err[160] = {0};
        bool allow_override = false;
#if defined(ANKI_3DS_EMULATOR) || defined(ANKI3DS_SELFTEST)
        allow_override = true;  // sdmc:/3ds/anki-https-probe/dns-server.txt: emulators have no DNS settings
#endif
        bool found = false;
#ifdef ANKI3DS_SELFTEST
        // emulators can't look names up: the test driver writes "host address" lines here
        if (FILE* hf = fopen("sdmc:/3ds/" APP_ID "/hosts.txt", "r")) {
            char h[256], a[32];
            while (!found && fscanf(hf, "%255s %31s", h, a) == 2)
                if (host == h) snprintf(ip, sizeof ip, "%s", a), found = true;
            fclose(hf);
        }
#endif
        if (!found &&
            probe_dns_with_context(host.c_str(), ip, dns_err, never_cancelled, nullptr, allow_override) != 0) {
            err = "Couldn't look up " + host + ": " + dns_err;
            return false;
        }
        CURL* curl = curl_easy_init();
        if (!curl) {
            err = "curl_easy_init failed";
            return false;
        }
        std::string mapping = host + ":443:" + ip;
        curl_slist* resolve = curl_slist_append(nullptr, mapping.c_str());
        curl_slist* hl = nullptr;
        for (auto& [k, v] : headers) hl = curl_slist_append(hl, (k + ": " + v).c_str());
        resp = HttpResponse();
        GetCtx ctx{&resp, &sink, &progress};
        char errbuf[CURL_ERROR_SIZE] = {0};
        curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
        curl_easy_setopt(curl, CURLOPT_RESOLVE, resolve);
        curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "https");
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
        curl_easy_setopt(curl, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
        curl_easy_setopt(curl, CURLOPT_SSLVERSION, (long)CURL_SSLVERSION_TLSv1_2);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
        curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
        curl_easy_setopt(curl, CURLOPT_CAINFO, "romfs:/cacert.pem");
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 20000L);
        // give up if nothing arrives for a minute
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 60L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(curl, CURLOPT_BUFFERSIZE, 32768L);
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, hl);
        curl_easy_setopt(curl, CURLOPT_USERAGENT, APP_ID "/" ANKI3DS_VERSION);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, get_body);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, get_header);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, get_progress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &ctx);
        curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);
        CURLcode rc = curl_easy_perform(curl);
        long code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
        resp.status = (int)code;
        char* next = nullptr;
        curl_easy_getinfo(curl, CURLINFO_REDIRECT_URL, &next);
        std::string next_url = next ? next : "";
        curl_slist_free_all(hl);
        curl_slist_free_all(resolve);
        curl_easy_cleanup(curl);
        if (rc != CURLE_OK) {
            err = ctx.cancelled ? "cancelled" : (errbuf[0] ? errbuf : curl_easy_strerror(rc));
            return false;
        }
        if (code >= 300 && code < 400 && !next_url.empty()) {
            url = next_url;
            continue;
        }
        return true;
    }
    err = "Too many redirects.";
    return false;
}

}  // namespace anki

#endif
