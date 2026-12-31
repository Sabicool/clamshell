#include <chrono>
#include "card_view.h"
#include "media_path.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <sys/stat.h>
#include <unordered_map>
#include <vector>

#include "litehtml.h"
#include "mathlite.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_PSD
#define STBI_NO_HDR
#define STBI_NO_PIC
#define STBI_NO_PNM
#include "stb/stb_image.h"

#define NANOSVG_IMPLEMENTATION
#define NANOSVGRAST_IMPLEMENTATION
#include "nanosvg/nanosvg.h"
#include "nanosvg/nanosvgrast.h"
#include <list>
#include <set>
#include <mutex>

#include "webp/decode.h"
#include "webp/demux.h"

#include <csetjmp>
extern "C" {
#include "jpeglib.h"
}
#include "spng.h"

namespace anki {

using namespace litehtml;

namespace {

struct FontHandle {
    FaceId face;
    float px;
    int decoration;
    FontMetricsPx m;
};

uint32_t to_argb(const web_color& c) { return rgba(c.red, c.green, c.blue, c.alpha); }

// Night mode at draw time: near-white fills become the night background and
// near-black text and lines become light, whatever the CSS cascade decided.
// Cards with their own colours keep them.
static bool near_white(const web_color& c) { return c.alpha > 200 && c.red > 235 && c.green > 235 && c.blue > 235; }
static bool near_black(const web_color& c) { return c.alpha > 200 && c.red < 60 && c.green < 60 && c.blue < 60; }
static const uint32_t NIGHT_BG = 0xFF2B2B2B, NIGHT_FG = 0xFFE8E8E8;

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

// Scripts can't run here (no JS engine yet), and litehtml mis-measures line
// boxes that contain <script> elements, so remove them before layout.
std::string strip_scripts(const std::string& html) {
    std::string out;
    size_t i = 0;
    while (i < html.size()) {
        size_t p = i;
        while (true) {
            p = html.find('<', p);
            if (p == std::string::npos) break;
            if (html.size() - p >= 7 && strncasecmp(html.c_str() + p, "<script", 7) == 0) break;
            p++;
        }
        if (p == std::string::npos) {
            out += html.substr(i);
            break;
        }
        out += html.substr(i, p - i);
        size_t e = p;
        bool found = false;
        while ((e = html.find('<', e + 1)) != std::string::npos)
            if (html.size() - e >= 9 && strncasecmp(html.c_str() + e, "</script", 8) == 0) {
                found = true;
                break;
            }
        if (!found) break;
        size_t close = html.find('>', e);
        i = close == std::string::npos ? html.size() : close + 1;
    }
    return out;
}

bool webp_info(const std::string& path, int& w, int& h) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) return false;
    uint8_t buf[64];
    size_t n = fread(buf, 1, sizeof buf, f);
    fclose(f);
    return n >= 30 && WebPGetInfo(buf, n, &w, &h);
}

// Anki's built-in Image Occlusion draws its masks with JavaScript onto a canvas,
// reading hidden <div class="cloze" data-shape=...> markers. Without JS we move
// those markers into the image container as absolutely positioned boxes.
std::string io_fallback(const std::string& html, const std::string& media_dir) {
    size_t cont = html.find("id=\"image-occlusion-container\"");
    if (cont == std::string::npos || html.find("data-shape=") == std::string::npos) return html;
    // natural image size (for older notes that store pixel coordinates)
    float img_w = 0, img_h = 0;
    size_t img = html.find("<img", cont);
    if (img != std::string::npos) {
        size_t src = html.find("src=\"", img);
        size_t end = src == std::string::npos ? std::string::npos : html.find('"', src + 5);
        if (end != std::string::npos) {
            std::string name = url_decode(html.substr(src + 5, end - src - 5));
            int w, h, n;
            std::string ipath = media_read_path(media_dir, name);
            if (stbi_info(ipath.c_str(), &w, &h, &n) || webp_info(ipath, w, h)) {
                img_w = (float)w;
                img_h = (float)h;
            }
        }
    }
    auto attr = [](const std::string& tag, const char* name) -> std::string {
        std::string key = std::string(name) + "=\"";
        size_t p = tag.find(key);
        if (p == std::string::npos) return "";
        size_t e = tag.find('"', p + key.size());
        return e == std::string::npos ? "" : tag.substr(p + key.size(), e - p - key.size());
    };
    std::string shapes;
    std::string out;
    size_t i = 0;
    while (true) {
        size_t p = html.find("<div class=\"cloze", i);
        if (p == std::string::npos) break;
        size_t e = html.find("</div>", p);
        if (e == std::string::npos) break;
        std::string tag = html.substr(p, html.find('>', p) - p + 1);
        if (tag.find("data-shape=") == std::string::npos) {
            out += html.substr(i, e + 6 - i);
            i = e + 6;
            continue;
        }
        out += html.substr(i, p - i);
        i = e + 6;
        std::string shape = attr(tag, "data-shape");
        std::string cls = tag.find("cloze-inactive") != std::string::npos ? "io-inactive"
                          : tag.find("cloze-highlight") != std::string::npos ? "io-highlight"
                                                                             : "io-active";
        float l = 0, t = 0, w = 0, h = 0;
        auto num = [&](const char* n) { std::string v = attr(tag, n); return v.empty() ? 0.0f : (float)atof(v.c_str()); };
        if (shape == "rect" || shape == "text") {
            l = num("data-left"); t = num("data-top"); w = num("data-width"); h = num("data-height");
        } else if (shape == "ellipse") {
            l = num("data-left"); t = num("data-top"); w = 2 * num("data-rx"); h = 2 * num("data-ry");
        } else if (shape == "polygon") {
            std::string pts = attr(tag, "data-points");
            float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f;
            const char* c = pts.c_str();
            while (*c) {
                char* endp;
                float x = strtof(c, &endp);
                if (endp == c) { c++; continue; }
                c = endp;
                while (*c == ',' || *c == ' ') c++;
                float y = strtof(c, &endp);
                if (endp == c) break;
                c = endp;
                while (*c == ' ') c++;
                minx = std::min(minx, x); maxx = std::max(maxx, x);
                miny = std::min(miny, y); maxy = std::max(maxy, y);
            }
            if (maxx >= minx) { l = minx; t = miny; w = maxx - minx; h = maxy - miny; }
        }
        bool normalized = l <= 1.0f && t <= 1.0f && w <= 1.0f && h <= 1.0f;
        if (!normalized) {
            if (img_w <= 0) continue;
            l /= img_w; w /= img_w; t /= img_h; h /= img_h;
        }
        char style[200];
        snprintf(style, sizeof style, "left:%.3f%%;top:%.3f%%;width:%.3f%%;height:%.3f%%%s", l * 100, t * 100, w * 100,
                 h * 100, shape == "ellipse" ? ";border-radius:50%" : "");
        if (shape != "text") shapes += "<div class=\"io-mask " + cls + "\" style=\"" + style + "\"></div>";
    }
    out += html.substr(i);
    size_t canvas = out.find("<canvas id=\"image-occlusion-canvas\"");
    if (canvas == std::string::npos) canvas = out.find("</div>", out.find("id=\"image-occlusion-container\""));
    if (canvas != std::string::npos) out.insert(canvas, shapes);
    return out;
}

// Base styles: what Anki's reviewer adds around every card.
const char* BASE_CSS = R"CSS(
html { background: #ffffff; }
[hidden] { display: none !important; }
body { margin: 6px; overflow-wrap: break-word; }
.card { font-family: sans-serif; font-size: 20px; text-align: center; color: black; background-color: white; }
img { max-width: 100%; height: auto; }
img.clamshell-emoji { height: 1.15em; width: auto; max-width: none; vertical-align: -0.22em; margin: 0 0.05em; display: inline; }
.cloze { font-weight: bold; color: #0000ff; }
.cloze-inactive { }
hr#answer { margin: 8px 0; }
table { border-collapse: collapse; }
sub, sup { font-size: 75%; }
.mjx { white-space: nowrap; display: inline-block; }  /* one box: a line never breaks inside a formula (litehtml ignores nowrap across its spans) */
.mjx-frac { display: inline-table; vertical-align: middle; border-collapse: collapse; font-size: 85%; margin: 0 2px; }
.mjx-frac .mjx-frac { font-size: 100%; }
.mjx-dfrac { font-size: 100%; }
.mjx-row { display: table-row; }
.mjx-num, .mjx-den { display: table-cell; text-align: center; padding: 0 2px; line-height: 1.2; white-space: nowrap; }
.mjx-num { border-bottom: 1px solid; }
.mjx-stack { display: inline-table; vertical-align: middle; border-collapse: collapse; margin: 0 2px; }
.mjx-base, .mjx-lab { display: table-cell; text-align: center; white-space: nowrap; line-height: 1.15; }
.mjx-lab { font-size: 70%; }
table.mjx-mat { display: inline-table; vertical-align: middle; border-collapse: collapse; margin: 0 2px; }
.mjx-mat td { padding: 1px 5px; border: none; }
.mjx-cell { text-align: center; white-space: nowrap; line-height: 1.3; }
.mjx-l { text-align: left; }
.mjx-r { text-align: right; }
.mjx-mat td.mjx-fence { vertical-align: middle; font-weight: 300; line-height: 1; padding: 0 1px; }
a { color: #1a5fb4; text-decoration: none; }
button { font: inherit; font-size: 0.85em; color: #202020; background-color: #e4e4e4; border: none; border-radius: 4px; padding: 2px 6px; }
#image-occlusion-container { position: relative; display: inline-block; }
#image-occlusion-container img { display: block; max-width: 100%; }
#image-occlusion-canvas { display: none; }
.io-mask { position: absolute; border: 1px solid #212121; }
.io-active { background-color: #ff8e8e; }
.io-inactive { background-color: #ffeba2; }
.io-highlight { background-color: transparent; border: 2px solid #ff8e8e; }
)CSS";

// Optional: sections normally opened by JavaScript buttons.
const char* REVEAL_CSS = R"CSS(
.ExtraResourceContent, .hints, div.hint, .hidden-content, [data-anki3ds-reveal] { display: block !important; }
)CSS";

// Applied after the note type's CSS: controls that only work with JavaScript.
// Buttons that open a note's extra sections stay (the "Therapeutic Guidelines"
// and "Source" boxes on Malleus cards, say): they show which sections have
// something in them, as on the desktop, and the bottom screen's "Show extra
// sections" opens them.
const char* COMPAT_CSS = R"CSS(
button:not(.ExtraResourceButton), input, select, textarea { display: none !important; }
button { cursor: default; }
.ExtraResourceButtonTitle { width: auto !important; }
)CSS";

const char* NIGHT_CSS = R"CSS(
html.night-mode, body.card.nightMode { background-color: #2b2b2b !important; background-image: none !important; color: #e8e8e8 !important; }
.cloze { color: #7cb7ff; }
)CSS";

// Decoded images, shared by every card view: the answer side shows the
// question's images again, and cards repeat images. Reading from the SD card
// and decoding (WebP especially) is the slowest part of showing a card on a
// 3DS, so the app also decodes a card's images ahead on its worker thread
// (preload_media_images); hence the lock. Least recently used goes first.
class ImageCache {
public:
    std::shared_ptr<Image> find(const std::string& key, bool& known) {
        std::lock_guard<std::mutex> l(m_);
        auto it = map_.find(key);
        known = it != map_.end();
        if (!known) return nullptr;
        order_.splice(order_.begin(), order_, it->second.pos);
        return it->second.img;
    }
    void clear() {
        std::lock_guard<std::mutex> l(m_);
        map_.clear();
        order_.clear();
        bytes_ = 0;
    }
    void put(const std::string& key, std::shared_ptr<Image> img) {
        std::lock_guard<std::mutex> l(m_);
        size_t bytes = img ? img->px.size() * 4 : 0;
        if (bytes > LIMIT / 2 || map_.count(key)) return;
        order_.push_front(key);
        map_[key] = {img, order_.begin(), bytes};
        bytes_ += bytes;
        while (bytes_ > LIMIT && !order_.empty()) {
            auto it = map_.find(order_.back());
            bytes_ -= it->second.bytes;
            map_.erase(it);
            order_.pop_back();
        }
    }

private:
    static constexpr size_t LIMIT = 6u * 1024 * 1024;  // the 3DS has ~75 MB in all
    struct Entry {
        std::shared_ptr<Image> img;  // null: the file is missing or unreadable
        std::list<std::string>::iterator pos;
        size_t bytes;
    };
    std::mutex m_;
    std::unordered_map<std::string, Entry> map_;
    std::list<std::string> order_;
    size_t bytes_ = 0;
};
ImageCache g_images;

// Images wider than this are scaled down when decoded: the 3DS screen is 400
// pixels wide, and the magnifier needs some detail to spare.
const int MAX_IMAGE_W = 800;
const int MAX_IMAGE_H = 2400;
// Images bigger than this aren't decoded at all (PNG and JPEG decode at full
// size first): 4 million pixels is 16 MB while decoding.
const int64_t MAX_SOURCE_PIXELS = 4000000;

// the size to keep an image at: within MAX_IMAGE_W x MAX_IMAGE_H, never larger
void fit(int w, int h, int& tw, int& th) {
    double scale = std::min({1.0, (double)MAX_IMAGE_W / w, (double)MAX_IMAGE_H / h});
    tw = std::max(1, (int)(w * scale));
    th = std::max(1, (int)(h * scale));
}

std::shared_ptr<Image> to_image(const unsigned char* data, int w, int h) {
    int tw, th;
    fit(w, h, tw, th);
    auto img = std::make_shared<Image>();
    img->w = tw;
    img->h = th;
    img->px.resize((size_t)tw * th);
    for (int y = 0; y < th; y++) {
        int sy = (int)((int64_t)y * h / th);
        for (int x = 0; x < tw; x++) {
            int sx = (int)((int64_t)x * w / tw);
            const unsigned char* p = data + ((size_t)sy * w + sx) * 4;
            img->px[(size_t)y * tw + x] = rgba(p[0], p[1], p[2], p[3]);
        }
    }
    return img;
}

std::shared_ptr<Image> decode_webp(const std::vector<uint8_t>& buf) {
    WebPDecoderConfig cfg;
    if (!WebPInitDecoderConfig(&cfg) || WebPGetFeatures(buf.data(), buf.size(), &cfg.input) != VP8_STATUS_OK)
        return nullptr;
    int w = cfg.input.width, h = cfg.input.height;
    if (w <= 0 || h <= 0) return nullptr;
    if (cfg.input.has_animation) {
        if ((int64_t)w * h > MAX_SOURCE_PIXELS) return nullptr;
        // animated WebP: show the first frame
        std::shared_ptr<Image> img;
        WebPData wd{buf.data(), buf.size()};
        WebPAnimDecoderOptions o;
        WebPAnimDecoderOptionsInit(&o);
        o.color_mode = MODE_RGBA;
        if (WebPAnimDecoder* dec = WebPAnimDecoderNew(&wd, &o)) {
            WebPAnimInfo info;
            uint8_t* frame = nullptr;
            int ts = 0;
            if (WebPAnimDecoderGetInfo(dec, &info) && WebPAnimDecoderGetNext(dec, &frame, &ts))
                img = to_image(frame, (int)info.canvas_width, (int)info.canvas_height);
            WebPAnimDecoderDelete(dec);
        }
        return img;
    }
    // Decode straight to the size shown, without the smoothing passes: much
    // less work for a 400-pixel screen.
    int tw, th;
    fit(w, h, tw, th);
    if (tw != w || th != h) {
        cfg.options.use_scaling = 1;
        cfg.options.scaled_width = tw;
        cfg.options.scaled_height = th;
    }
    cfg.options.no_fancy_upsampling = 1;
    cfg.output.colorspace = MODE_RGBA;
    if (WebPDecode(buf.data(), buf.size(), &cfg) != VP8_STATUS_OK) {
        WebPFreeDecBuffer(&cfg.output);
        return nullptr;
    }
    auto img = to_image(cfg.output.u.RGBA.rgba, tw, th);
    WebPFreeDecBuffer(&cfg.output);
    return img;
}

// ------------------------------------------------- JPEG and PNG, shrunk as read
// Scanned pages are often 6 to 15 million pixels; decoded whole (as stb_image
// does) that's 24 to 60 MB, more than a 3DS can spare. These read the file a
// row at a time and average the rows down to the size shown, so memory goes
// with the screen, not the source. JPEGs are first scaled by 1/2, 1/4 or 1/8
// inside the decoder, which also makes them several times quicker.

// Averages rows of a sw x sh RGBA image down to tw x th as they arrive.
struct RowShrinker {
    int sw, sh, tw, th, ty = 0, rows = 0;
    std::vector<int> col;          // source column -> target column
    std::vector<uint32_t> per_col;  // source columns in each target column
    std::vector<uint32_t> acc;      // sums for the target row being built
    std::shared_ptr<Image> img;
    RowShrinker(int sw_, int sh_) : sw(sw_), sh(sh_) {
        fit(sw, sh, tw, th);
        col.resize(sw);
        per_col.assign(tw, 0);
        for (int x = 0; x < sw; x++) per_col[col[x] = (int)((int64_t)x * tw / sw)]++;
        acc.assign((size_t)tw * 4, 0);
        img = std::make_shared<Image>();
        img->w = tw;
        img->h = th;
        img->px.resize((size_t)tw * th);
    }
    void flush() {
        if (rows && ty < th) {
            uint32_t* out = &img->px[(size_t)ty * tw];
            for (int x = 0; x < tw; x++) {
                uint32_t n = per_col[x] * rows, *a = &acc[(size_t)x * 4];
                out[x] = rgba((uint8_t)(a[0] / n), (uint8_t)(a[1] / n), (uint8_t)(a[2] / n), (uint8_t)(a[3] / n));
            }
        }
        std::fill(acc.begin(), acc.end(), 0);
        rows = 0;
    }
    // row y of the source, sw RGBA pixels
    void add(int y, const uint8_t* p) {
        int t = (int)((int64_t)y * th / sh);
        if (t != ty) {
            flush();
            ty = t;
        }
        for (int x = 0; x < sw; x++, p += 4) {
            uint32_t* a = &acc[(size_t)col[x] * 4];
            a[0] += p[0], a[1] += p[1], a[2] += p[2], a[3] += p[3];
        }
        rows++;
    }
    std::shared_ptr<Image> finish() {
        flush();
        return img;
    }
};

// Sizes past these aren't tried: decoding takes too long on a 3DS (about a
// second per 5 million pixels), or a progressive JPEG needs its whole image
// in memory (about 3 bytes a pixel).
const int64_t MAX_STREAMED_PIXELS = 60000000;
const int64_t MAX_PROGRESSIVE_JPEG_PIXELS = 8000000;

struct JpegError {
    jpeg_error_mgr mgr;
    jmp_buf jump;
};
void jpeg_error_jump(j_common_ptr c) { longjmp(((JpegError*)c->err)->jump, 1); }
void jpeg_no_message(j_common_ptr, int) {}

// Everything libjpeg touches is set up before setjmp, so a longjmp back here
// skips no destructors.
std::shared_ptr<Image> decode_jpeg(FILE* f) {
    jpeg_decompress_struct cinfo;
    JpegError err;
    std::unique_ptr<RowShrinker> shrink;
    std::vector<uint8_t> line, rgba_row;
    cinfo.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = jpeg_error_jump;
    err.mgr.emit_message = jpeg_no_message;
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&cinfo);
        return nullptr;
    }
    jpeg_create_decompress(&cinfo);
    jpeg_stdio_src(&cinfo, f);
    jpeg_read_header(&cinfo, TRUE);
    int64_t px = (int64_t)cinfo.image_width * cinfo.image_height;
    if (px > MAX_STREAMED_PIXELS || (cinfo.progressive_mode && px > MAX_PROGRESSIVE_JPEG_PIXELS)) {
        jpeg_destroy_decompress(&cinfo);
        return nullptr;
    }
    bool cmyk = cinfo.jpeg_color_space == JCS_CMYK || cinfo.jpeg_color_space == JCS_YCCK;
    cinfo.out_color_space = cmyk ? JCS_CMYK : JCS_RGB;
    // the most the decoder can scale by while staying at least the size shown
    int tw, th;
    fit((int)cinfo.image_width, (int)cinfo.image_height, tw, th);
    cinfo.scale_num = 1;
    cinfo.scale_denom = 1;
    for (unsigned d : {8u, 4u, 2u})
        if (cinfo.image_width / d >= (unsigned)tw && cinfo.image_height / d >= (unsigned)th) {
            cinfo.scale_denom = d;
            break;
        }
    cinfo.dct_method = JDCT_IFAST;
    cinfo.do_fancy_upsampling = FALSE;
    jpeg_start_decompress(&cinfo);
    int w = (int)cinfo.output_width, h = (int)cinfo.output_height, comps = cinfo.output_components;
    shrink.reset(new RowShrinker(w, h));
    line.resize((size_t)w * comps);
    rgba_row.resize((size_t)w * 4);
    bool adobe = cinfo.saw_Adobe_marker;
    while (cinfo.output_scanline < cinfo.output_height) {
        int y = (int)cinfo.output_scanline;
        JSAMPROW row = line.data();
        if (jpeg_read_scanlines(&cinfo, &row, 1) != 1) break;
        uint8_t* o = rgba_row.data();
        const uint8_t* i = line.data();
        for (int x = 0; x < w; x++, o += 4, i += comps) {
            if (comps == 4) {  // CMYK; Adobe's files store it inverted
                int c = i[0], m = i[1], yy = i[2], k = i[3];
                if (!adobe) c = 255 - c, m = 255 - m, yy = 255 - yy, k = 255 - k;
                o[0] = (uint8_t)(c * k / 255), o[1] = (uint8_t)(m * k / 255), o[2] = (uint8_t)(yy * k / 255);
            } else if (comps == 3) {
                o[0] = i[0], o[1] = i[1], o[2] = i[2];
            } else {
                o[0] = o[1] = o[2] = i[0];
            }
            o[3] = 255;
        }
        shrink->add(y, rgba_row.data());
    }
    jpeg_finish_decompress(&cinfo);
    jpeg_destroy_decompress(&cinfo);
    return shrink->finish();
}

// nullptr if it isn't a PNG this can read (interlaced ones are left to stb_image)
std::shared_ptr<Image> decode_png(FILE* f) {
    spng_ctx* ctx = spng_ctx_new(0);
    if (!ctx) return nullptr;
    std::shared_ptr<Image> img;
    spng_ihdr ihdr;
    size_t row_bytes = 0;
    spng_set_crc_action(ctx, SPNG_CRC_USE, SPNG_CRC_USE);  // show slightly damaged files anyway
    spng_set_chunk_limits(ctx, 4 << 20, 16 << 20);
    if (spng_set_png_file(ctx, f) == 0 && spng_get_ihdr(ctx, &ihdr) == 0 && !ihdr.interlace_method &&
        (int64_t)ihdr.width * ihdr.height <= MAX_STREAMED_PIXELS &&
        spng_decoded_image_size(ctx, SPNG_FMT_RGBA8, &row_bytes) == 0 &&
        spng_decode_image(ctx, nullptr, 0, SPNG_FMT_RGBA8, SPNG_DECODE_TRNS | SPNG_DECODE_PROGRESSIVE) == 0) {
        RowShrinker shrink((int)ihdr.width, (int)ihdr.height);
        std::vector<uint8_t> row((size_t)ihdr.width * 4);
        int r = 0;
        for (int y = 0; y < (int)ihdr.height; y++) {
            r = spng_decode_row(ctx, row.data(), row.size());
            if (r != 0 && r != SPNG_EOI) break;
            shrink.add(y, row.data());
            if (r == SPNG_EOI) break;
        }
        if (r == 0 || r == SPNG_EOI) img = shrink.finish();
    }
    spng_ctx_free(ctx);
    return img;
}

// nanosvg ignores <use>, so labels that SVG exporters (dvisvgm, cairo,
// matplotlib) draw as glyphs defined once in <defs> and placed with <use>
// vanish. This copies what each <use> points to in its place, inside a <g>
// moved by its x and y, before nanosvg sees the file.
namespace {
// the value of attribute `name` in the start tag `tag`, or npos in `at`
std::string svg_attr(const std::string& tag, const char* name, size_t* at = nullptr) {
    size_t n = strlen(name);
    for (size_t i = tag.find(name); i != std::string::npos; i = tag.find(name, i + 1)) {
        char before = i ? tag[i - 1] : ' ';
        if (!isspace((unsigned char)before)) continue;
        size_t j = i + n;
        while (j < tag.size() && isspace((unsigned char)tag[j])) j++;
        if (j >= tag.size() || tag[j] != '=') continue;
        j++;
        while (j < tag.size() && isspace((unsigned char)tag[j])) j++;
        if (j >= tag.size() || (tag[j] != '"' && tag[j] != '\'')) continue;
        size_t e = tag.find(tag[j], j + 1);
        if (e == std::string::npos) return "";
        if (at) *at = i;
        return tag.substr(j + 1, e - j - 1);
    }
    if (at) *at = std::string::npos;
    return "";
}
std::string tag_name(const std::string& s, size_t lt) {
    size_t e = lt + 1;
    while (e < s.size() && (isalnum((unsigned char)s[e]) || s[e] == ':' || s[e] == '-' || s[e] == '_')) e++;
    return s.substr(lt + 1, e - lt - 1);
}
// end of the element starting at `lt` (just past its end tag or "/>")
size_t element_end(const std::string& s, size_t lt) {
    size_t gt = s.find('>', lt);
    if (gt == std::string::npos) return std::string::npos;
    if (s[gt - 1] == '/') return gt + 1;
    std::string name = tag_name(s, lt);
    int depth = 1;
    size_t i = gt + 1;
    while (depth > 0) {
        size_t o = s.find('<', i);
        if (o == std::string::npos) return std::string::npos;
        if (s.compare(o, 2, "</") == 0) {
            if (tag_name(s, o + 1) == name) depth--;
        } else if (s[o + 1] != '!' && s[o + 1] != '?' && tag_name(s, o) == name) {
            size_t g = s.find('>', o);
            if (g == std::string::npos) return std::string::npos;
            if (s[g - 1] != '/') depth++;
        }
        i = s.find('>', o);
        if (i == std::string::npos) return std::string::npos;
        i++;
    }
    return i;
}
}  // namespace

std::string expand_svg_uses(const std::string& in) {
    if (in.find("<use") == std::string::npos) return in;
    // what each id names: the insides of a <g> or <symbol>, otherwise the element
    std::unordered_map<std::string, std::string> defs;
    for (size_t i = in.find(" id="); i != std::string::npos; i = in.find(" id=", i + 1)) {
        size_t lt = in.rfind('<', i);
        if (lt == std::string::npos || in.find('>', lt) < i) continue;
        size_t gt = in.find('>', lt), end = element_end(in, lt);
        if (gt == std::string::npos || end == std::string::npos) continue;
        std::string start = in.substr(lt, gt + 1 - lt), name = tag_name(in, lt);
        std::string id = svg_attr(start, "id");
        if (id.empty() || defs.count(id)) continue;
        if ((name == "g" || name == "symbol") && in[gt - 1] != '/') {
            defs[id] = in.substr(gt + 1, in.rfind('<', end - 1) - gt - 1);
        } else {
            size_t at;
            svg_attr(start, "id", &at);
            std::string el = in.substr(lt, end - lt);
            el.replace(at, 2, "data-id");  // a copy mustn't claim the id again
            defs[id] = el;
        }
    }
    std::string out = in;
    for (int pass = 0; pass < 4 && out.find("<use") != std::string::npos; pass++) {  // <use> inside what's copied
        std::string next;
        next.reserve(out.size() * 2);
        size_t i = 0;
        for (size_t u = out.find("<use", i); u != std::string::npos; u = out.find("<use", i)) {
            char c = u + 4 < out.size() ? out[u + 4] : 0;
            size_t end = element_end(out, u);
            if (!(isspace((unsigned char)c) || c == '/' || c == '>') || end == std::string::npos) {
                next.append(out, i, u + 4 - i);
                i = u + 4;
                continue;
            }
            next.append(out, i, u - i);
            std::string tag = out.substr(u, out.find('>', u) + 1 - u);
            std::string href = svg_attr(tag, "xlink:href");
            if (href.empty()) href = svg_attr(tag, "href");
            auto d = href.size() > 1 && href[0] == '#' ? defs.find(href.substr(1)) : defs.end();
            if (d != defs.end() && next.size() + d->second.size() < (8u << 20)) {
                std::string x = svg_attr(tag, "x"), y = svg_attr(tag, "y"), t = svg_attr(tag, "transform");
                std::string tf = t;
                if (!x.empty() || !y.empty())
                    tf += (tf.empty() ? "" : " ") + std::string("translate(") + (x.empty() ? "0" : x) + "," +
                          (y.empty() ? "0" : y) + ")";
                next += "<g";
                if (!tf.empty()) next += " transform=\"" + tf + "\"";
                for (const char* a : {"fill", "stroke", "stroke-width", "style", "opacity", "fill-opacity", "class"}) {
                    std::string v = svg_attr(tag, a);
                    if (!v.empty()) next += std::string(" ") + a + "=\"" + v + "\"";
                }
                next += ">" + d->second + "</g>";
            }
            i = end;
        }
        next.append(out, i, std::string::npos);
        out.swap(next);
    }
    return out;
}

thread_local long t_file_bytes = -1;  // size of the file decode_file last read, -1 if it couldn't

std::shared_ptr<Image> decode_file(const std::string& path, const std::string& name) {
    t_file_bytes = -1;
    bool svg = name.size() > 4 && strcasecmp(name.c_str() + name.size() - 4, ".svg") == 0;
    if (svg) {
        // Image Occlusion masks are SVG; rasterise them with nanosvg.
        std::shared_ptr<Image> img;
        NSVGimage* doc = nullptr;
        if (FILE* f = fopen(path.c_str(), "rb")) {
            std::string text;
            char chunk[16384];
            size_t got;
            while ((got = fread(chunk, 1, sizeof chunk, f)) > 0) text.append(chunk, got);
            fclose(f);
            t_file_bytes = (long)text.size();
            text = expand_svg_uses(text);
            doc = nsvgParse(&text[0], "px", 96.0f);  // parses in place
        }
        if (doc && doc->width > 0 && doc->height > 0) {
            int w, h;
            fit((int)doc->width, (int)doc->height, w, h);
            float scale = (float)w / doc->width;
            std::vector<unsigned char> data((size_t)w * h * 4);
            NSVGrasterizer* rast = nsvgCreateRasterizer();
            nsvgRasterize(rast, doc, 0, 0, scale, data.data(), w, h, w * 4);
            nsvgDeleteRasterizer(rast);
            img = to_image(data.data(), w, h);
        }
        if (doc) nsvgDelete(doc);
        return img;
    }
    // read the file once, then decode from memory; JPEGs and PNGs are read
    // a row at a time instead, whatever their size
    std::vector<uint8_t> buf;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        t_file_bytes = sz;
        unsigned char magic[8] = {};
        size_t got = fread(magic, 1, sizeof magic, f);
        fseek(f, 0, SEEK_SET);
        std::shared_ptr<Image> img;
        if (got >= 3 && magic[0] == 0xFF && magic[1] == 0xD8 && magic[2] == 0xFF) img = decode_jpeg(f);
        else if (got == 8 && memcmp(magic, "\x89PNG\r\n\x1a\n", 8) == 0) img = decode_png(f);
        if (img) {
            fclose(f);
            return img;
        }
        fseek(f, 0, SEEK_SET);
        if (sz > 12 && sz < 8 * 1024 * 1024) {
            buf.resize((size_t)sz);
            if (fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
        }
        fclose(f);
    }
    if (buf.size() < 12) return nullptr;
    if (memcmp(buf.data(), "RIFF", 4) == 0 && memcmp(buf.data() + 8, "WEBP", 4) == 0) return decode_webp(buf);
    int w = 0, h = 0, n = 0;
    if (!stbi_info_from_memory(buf.data(), (int)buf.size(), &w, &h, &n) || (int64_t)w * h > MAX_SOURCE_PIXELS)
        return nullptr;
    unsigned char* data = stbi_load_from_memory(buf.data(), (int)buf.size(), &w, &h, &n, 4);
    if (!data) return nullptr;
    auto img = to_image(data, w, h);
    stbi_image_free(data);
    return img;
}

}  // namespace

// ---------------------------------------------------------------- image cache
// Images that are slow to load (big PNGs and WebPs: seconds on a 3DS) are
// kept as screen-sized copies in g_image_cache_dir, in QOI, a simple lossless
// format that decodes quickly. The originals and the collection are untouched:
// the copies only ever exist on this device.

std::string g_image_cache_dir;
double g_image_cache_min_ms = 300;
void (*g_image_cache_write)(const std::string& path, std::shared_ptr<const Image> img) = nullptr;

namespace {

const char CACHE_MAGIC[4] = {'C', 'L', 'I', '1'};

uint64_t fnv1a(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}

template <class Out>
void put32(Out& o, uint32_t v) {
    for (int i = 3; i >= 0; i--) o.push_back((uint8_t)(v >> (i * 8)));
}

// Writes straight to a file through a small buffer: a copy of a big image is
// megabytes, and the 3DS's heap often has no single block that size free.
struct FileOut {
    FILE* f;
    uint8_t buf[16384];
    size_t n = 0;
    bool ok = true;
    explicit FileOut(FILE* file) : f(file) {}
    void push_back(uint8_t b) {
        buf[n++] = b;
        if (n == sizeof buf) flush();
    }
    void flush() {
        if (n && fwrite(buf, 1, n, f) != n) ok = false;
        n = 0;
    }
    int end() { return 0; }
    void insert(int, std::initializer_list<uint8_t> bytes) {
        for (uint8_t b : bytes) push_back(b);
    }
    void insert(int, const char* a, const char* b) {
        while (a != b) push_back((uint8_t)*a++);
    }
};
uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

// QOI (https://qoiformat.org), RGBA; preceded by our magic and the original's size
template <class Out>
void qoi_encode_to(const Image& img, uint64_t source_size, Out& o) {
    o.insert(o.end(), CACHE_MAGIC, CACHE_MAGIC + 4);
    put32(o, (uint32_t)(source_size >> 32));
    put32(o, (uint32_t)source_size);
    o.insert(o.end(), {'q', 'o', 'i', 'f'});
    put32(o, (uint32_t)img.w);
    put32(o, (uint32_t)img.h);
    o.push_back(4);
    o.push_back(0);
    uint8_t index[64][4] = {};
    uint8_t pr = 0, pg = 0, pb = 0, pa = 255;
    int run = 0;
    size_t n = img.px.size();
    for (size_t i = 0; i < n; i++) {
        uint32_t p = img.px[i];
        uint8_t a = p >> 24, r = p >> 16, g = p >> 8, b = p;
        if (r == pr && g == pg && b == pb && a == pa) {
            if (++run == 62 || i == n - 1) {
                o.push_back(0xC0 | (run - 1));
                run = 0;
            }
            continue;
        }
        if (run) {
            o.push_back(0xC0 | (run - 1));
            run = 0;
        }
        int h = (r * 3 + g * 5 + b * 7 + a * 11) % 64;
        if (index[h][0] == r && index[h][1] == g && index[h][2] == b && index[h][3] == a) {
            o.push_back((uint8_t)h);
        } else {
            index[h][0] = r, index[h][1] = g, index[h][2] = b, index[h][3] = a;
            if (a == pa) {
                int8_t dr = (int8_t)(r - pr), dg = (int8_t)(g - pg), db = (int8_t)(b - pb);
                int8_t dr_dg = (int8_t)(dr - dg), db_dg = (int8_t)(db - dg);
                if (dr > -3 && dr < 2 && dg > -3 && dg < 2 && db > -3 && db < 2) {
                    o.push_back(0x40 | (dr + 2) << 4 | (dg + 2) << 2 | (db + 2));
                } else if (dr_dg > -9 && dr_dg < 8 && dg > -33 && dg < 32 && db_dg > -9 && db_dg < 8) {
                    o.push_back(0x80 | (dg + 32));
                    o.push_back((dr_dg + 8) << 4 | (db_dg + 8));
                } else {
                    o.insert(o.end(), {0xFE, r, g, b});
                }
            } else {
                o.insert(o.end(), {0xFF, r, g, b, a});
            }
        }
        pr = r, pg = g, pb = b, pa = a;
    }
    o.insert(o.end(), {0, 0, 0, 0, 0, 0, 0, 1});
}

std::vector<uint8_t> qoi_encode(const Image& img, uint64_t source_size) {
    std::vector<uint8_t> o;
    qoi_encode_to(img, source_size, o);
    return o;
}

// Stands in for the copy of an image that's on the SD card but can't be shown
// (too big, or a format we can't read), so it isn't looked for again: on a 3DS
// each look in collection.media costs about two seconds.
// Version 1: before 0.6.2 big JPEGs and PNGs couldn't be read, so the "CLI0"
// markers written then are tried again once (stale_unreadable_marker).
const char CACHE_UNREADABLE[4] = {'C', 'L', 'I', '1'};
const char CACHE_UNREADABLE_OLD[4] = {'C', 'L', 'I', '0'};

// True (and the file removed) if path holds a "CLI0" marker.
bool stale_unreadable_marker(const std::string& path) {
    char b[5];
    size_t n = 0;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        n = fread(b, 1, sizeof b, f);
        fclose(f);
    }
    if (n != 4 || memcmp(b, CACHE_UNREADABLE_OLD, 4) != 0) return false;
    remove(path.c_str());
    return true;
}

// The copy is written whole under a temporary name, then renamed, so a power
// cut never leaves half a copy. False if it couldn't be written.
bool write_cache_file_impl(const Image& img, const std::string& path) {
    struct stat st;
    if (stat(path.c_str(), &st) == 0 && !stale_unreadable_marker(path))
        return true;  // already there (FAT's rename won't replace it)
    std::string tmp = path + ".tmp";
    FILE* f = fopen(tmp.c_str(), "wb");
    if (!f) return false;
    auto out = std::make_unique<FileOut>(f);
    if (img.w == 0) out->insert(0, CACHE_UNREADABLE, CACHE_UNREADABLE + 4);  // see CACHE_UNREADABLE
    else qoi_encode_to(img, 0, *out);
    out->flush();
    bool ok = fclose(f) == 0 && out->ok;
    if (!ok || rename(tmp.c_str(), path.c_str()) != 0) {
        remove(tmp.c_str());
        return false;
    }
    return true;
}

std::shared_ptr<Image> qoi_decode(const std::vector<uint8_t>& d) {
    const size_t head = 12 + 14;
    if (d.size() < head + 8 || memcmp(d.data(), CACHE_MAGIC, 4) != 0 || memcmp(d.data() + 12, "qoif", 4) != 0)
        return nullptr;
    int w = (int)get32(d.data() + 16), h = (int)get32(d.data() + 20);
    if (w <= 0 || h <= 0 || w > MAX_IMAGE_W || h > MAX_IMAGE_H) return nullptr;
    auto img = std::make_shared<Image>();
    img->w = w;
    img->h = h;
    img->px.resize((size_t)w * h);
    uint8_t index[64][4] = {};
    uint8_t r = 0, g = 0, b = 0, a = 255;
    size_t p = head, end = d.size() - 8;
    int run = 0;
    for (size_t i = 0; i < img->px.size(); i++) {
        if (run) {
            run--;
        } else if (p < end) {
            uint8_t b1 = d[p++];
            if (b1 == 0xFE) {
                if (p + 3 > end) return nullptr;
                r = d[p++], g = d[p++], b = d[p++];
            } else if (b1 == 0xFF) {
                if (p + 4 > end) return nullptr;
                r = d[p++], g = d[p++], b = d[p++], a = d[p++];
            } else if ((b1 & 0xC0) == 0x00) {
                r = index[b1][0], g = index[b1][1], b = index[b1][2], a = index[b1][3];
            } else if ((b1 & 0xC0) == 0x40) {
                r += ((b1 >> 4) & 3) - 2;
                g += ((b1 >> 2) & 3) - 2;
                b += (b1 & 3) - 2;
            } else if ((b1 & 0xC0) == 0x80) {
                if (p + 1 > end) return nullptr;
                uint8_t b2 = d[p++];
                int vg = (b1 & 0x3F) - 32;
                r += vg - 8 + ((b2 >> 4) & 15);
                g += vg;
                b += vg - 8 + (b2 & 15);
            } else {
                run = b1 & 0x3F;
            }
            int hsh = (r * 3 + g * 5 + b * 7 + a * 11) % 64;
            index[hsh][0] = r, index[hsh][1] = g, index[hsh][2] = b, index[hsh][3] = a;
        } else {
            return nullptr;  // truncated
        }
        img->px[i] = rgba(r, g, b, a);
    }
    return img;
}

// where an image's copy lives: 256 small folders, so finding one is quick on FAT
std::string cache_path(const std::string& name, std::string* dir_out = nullptr) {
    // SVGs' copies from before <use> was drawn (0.9.2) lack their labels: a new name leaves them behind
    bool svg = name.size() > 4 && strcasecmp(name.c_str() + name.size() - 4, ".svg") == 0;
    uint64_t h = fnv1a(svg ? name + "\n2" : name);
    char sub[8], file[24];
    snprintf(sub, sizeof sub, "%02x", (unsigned)(h >> 56));
    snprintf(file, sizeof file, "%016llx", (unsigned long long)h);
    std::string dir = g_image_cache_dir + "/" + sub;
    if (dir_out) *dir_out = dir;
    return dir + "/" + file + ".qoi";
}

void make_cache_dir(const std::string& dir) {
    static std::mutex dirs_lock;
    static std::set<std::string> made;
    std::lock_guard<std::mutex> l(dirs_lock);
    if (made.insert(dir).second) mkdir(dir.c_str(), 0777);
}

std::vector<uint8_t> read_all(const std::string& path) {
    std::vector<uint8_t> buf;
    if (FILE* f = fopen(path.c_str(), "rb")) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0 && sz < 16 * 1024 * 1024) {
            buf.resize((size_t)sz);
            if (fread(buf.data(), 1, buf.size(), f) != buf.size()) buf.clear();
        }
        fclose(f);
    }
    return buf;
}


}  // namespace

std::shared_ptr<Image> load_media_image(const std::string& media_dir, const std::string& name) {
    std::string key = media_dir + "/" + name;
    bool known = false;
    auto img = g_images.find(key, known);
    if (known) return img;
    // A screen-sized copy saved earlier? Looked up first, without touching the
    // original: on a 3DS, finding one file among Anki's thousands in
    // collection.media takes about two seconds (FAT reads the folder from the
    // start), whatever the file's size. The copies sit in 256 small folders.
    // (An image replaced under the same name keeps its old copy: Anki gives
    // changed images new names.)
    std::string cached;
    if (!g_image_cache_dir.empty() && media_dir != "" && name.rfind("clamshell-emoji", 0) != 0) {
        std::string dir;
        cached = cache_path(name, &dir);
        try {
            std::vector<uint8_t> data = read_all(cached);
            if (data.size() == 4 && memcmp(data.data(), CACHE_UNREADABLE, 4) == 0) {
                g_images.put(key, nullptr);  // known not to be showable
                return nullptr;
            }
            if (!data.empty()) img = qoi_decode(data);
        } catch (const std::bad_alloc&) {
            img = nullptr;
        }
        if (img) {
            g_images.put(key, img);
            return img;
        }
        make_cache_dir(dir);
    }
    auto t0 = std::chrono::steady_clock::now();
    try {
        img = decode_file(media_read_path(media_dir, name), name);
    } catch (const std::bad_alloc&) {
        img = nullptr;  // not enough memory for this one: show the card without it
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    // slow to load: keep a screen-sized copy for next time (written in the background)
    long bytes = t_file_bytes;
    // slow to load: keep a screen-sized copy for next time, or note that it can't
    // be shown (it's on the card, so that won't change), both written in the background
    if (!cached.empty() && (img ? ms >= g_image_cache_min_ms : bytes > 0)) {
        std::shared_ptr<const Image> keep = img ? img : std::make_shared<Image>();
        if (g_image_cache_write) g_image_cache_write(cached, keep);
        else write_cache_file_impl(*keep, cached);
    }
    if (ms > 300 && g_slow_image_log) {
        char line[400];
        snprintf(line, sizeof line, "slow image: %s, %ld KB, %s, %.0f ms", name.c_str(), bytes / 1024,
                 img ? (std::to_string(img->w) + "x" + std::to_string(img->h) + " kept").c_str() : "not shown", ms);
        g_slow_image_log(line);
    }
    g_images.put(key, img);
    return img;
}

void clear_media_image_cache() { g_images.clear(); }

bool write_cache_file(const Image& img, const std::string& path) { return write_cache_file_impl(img, path); }

int cache_media_image(const std::string& media_dir, const std::string& name) {
    if (g_image_cache_dir.empty() || media_dir.empty()) return -1;
    std::string dir, cached = cache_path(name, &dir);
    if (FILE* f = fopen(cached.c_str(), "rb")) {
        fclose(f);
        if (!stale_unreadable_marker(cached)) return 0;
    }
    make_cache_dir(dir);
    std::shared_ptr<Image> img;
    try {
        img = decode_file(media_read_path(media_dir, name), name);
        if (!img) {
            if (t_file_bytes > 0) write_cache_file_impl(Image(), cached);  // there but unshowable: don't look again
            return -1;
        }
        return write_cache_file_impl(*img, cached) ? 1 : -1;
    } catch (const std::bad_alloc&) {
        return -1;
    }
}

bool has_hidden_sections(const std::string& html) {
    // the selectors REVEAL_CSS opens
    for (const char* needle : {"ExtraResourceContent", "hidden-content", "data-anki3ds-reveal"})
        if (html.find(needle) != std::string::npos) return true;
    // class "hints" or "hint" (as a whole class name)
    for (size_t p = html.find("class="); p != std::string::npos; p = html.find("class=", p + 6)) {
        size_t q = html.find_first_of("\"'", p + 6), e = q == std::string::npos ? q : html.find(html[q], q + 1);
        if (e == std::string::npos) break;
        std::string cls = " " + html.substr(q + 1, e - q - 1) + " ";
        if (cls.find(" hint ") != std::string::npos || cls.find(" hints ") != std::string::npos) return true;
    }
    return false;
}
void (*g_slow_image_log)(const char*) = nullptr;

void preload_media_images(const std::string& media_dir, const std::string& html) {
    if (media_dir.empty()) return;
    // <img src="..."> (and src='...'); a script may add others, which load when shown
    size_t p = 0;
    while ((p = html.find("src=", p)) != std::string::npos) {
        p += 4;
        if (p >= html.size() || (html[p] != '"' && html[p] != '\'')) continue;
        char q = html[p++];
        size_t e = html.find(q, p);
        if (e == std::string::npos) break;
        std::string name = url_decode(html.substr(p, e - p));
        p = e;
        if (name.empty() || name.find("://") != std::string::npos || name.rfind("data:", 0) == 0) continue;
        load_media_image(media_dir, name);
    }
}

class CardContainer : public document_container {
public:
    FontLib& fonts;
    CardViewOptions opt;
    std::unordered_map<std::string, std::shared_ptr<Image>> images;
    std::vector<std::unique_ptr<FontHandle>> handles;

    explicit CardContainer(FontLib& f) : fonts(f) {}

    // Drawing transform for the magnifier: output = (layout - z) * zs.
    // At zs = 1 and z = 0 this is the normal render.
    float zs = 1.0f, zx = 0.0f, zy = 0.0f;
    // The page zoom (the text-size setting): the card is laid out
    // width / zoom CSS pixels wide at its own sizes and drawn at this scale,
    // like zooming a page in a browser, so text, spacing, borders and images
    // keep their proportions.
    float zoom = 1.0f;
    float layout_width() const { return opt.width / zoom; }
    int X(float v) const { return (int)std::floor((v - zx) * zs); }
    int Y(float v) const { return (int)std::floor((v - zy) * zs); }
    int L(float v) const { return (int)std::ceil(v * zs); }
    Rect R(const position& p) const { return {X(p.x), Y(p.y), L(p.width), L(p.height)}; }

    std::shared_ptr<Image> image(const std::string& src) {
        auto it = images.find(src);
        if (it != images.end()) return it->second;
        std::string name = url_decode(src);
        std::shared_ptr<Image> img;
        if (name.rfind("clamshell-emoji/", 0) == 0) img = load_media_image(opt.emoji_dir, name.substr(16));
        else if (name.find("://") == std::string::npos && !opt.media_dir.empty()) img = load_media_image(opt.media_dir, name);
        if (!img && getenv("ANKI3DS_DEBUG_IMG")) fprintf(stderr, "image failed: %s\n", name.c_str());
        images[src] = img;
        return img;
    }

    uint_ptr create_font(const font_description& d, const document*, font_metrics* fm) override {
        std::string fam = d.family;
        for (auto& ch : fam) ch = (char)tolower((unsigned char)ch);
        bool bold = d.weight >= 600;
        bool italic = d.style == font_style_italic;
        // Card text uses Roboto (as on AnkiDroid); DejaVu fills in missing characters.
        FaceId face = FACE_CARD;
        if (fam.find("mono") != std::string::npos || fam.find("courier") != std::string::npos ||
            fam.find("consol") != std::string::npos)
            face = FACE_MONO;
        else if (bold && italic) face = FACE_CARD_BOLD_ITALIC;
        else if (bold) face = FACE_CARD_BOLD;
        else if (italic) face = FACE_CARD_ITALIC;
        auto h = std::make_unique<FontHandle>();
        h->face = face;
        h->px = std::max(6.0f / zoom, (float)d.size);  // CSS pixels; drawn at zs
        h->decoration = d.decoration_line;
        h->m = fonts.metrics(face, h->px);
        if (fm) {
            fm->font_size = h->px;
            fm->ascent = std::ceil(h->m.ascent);
            fm->descent = std::ceil(h->m.descent);
            fm->height = fm->ascent + fm->descent;
            fm->x_height = h->m.x_height;
            fm->ch_width = h->m.zero_width;
            fm->draw_spaces = (d.decoration_line != text_decoration_line_none);
            fm->sub_shift = h->px * 0.25f;
            fm->super_shift = h->px * 0.35f;
        }
        handles.push_back(std::move(h));
        return (uint_ptr)handles.back().get();
    }
    void delete_font(uint_ptr) override {}
    pixel_t text_width(const char* text, uint_ptr hf) override {
        FontHandle* h = (FontHandle*)hf;
        return fonts.text_width(h->face, h->px, text);
    }
    void draw_text(uint_ptr hdc, const char* text, uint_ptr hf, web_color color, const position& pos) override {
        Canvas* c = (Canvas*)hdc;
        FontHandle* h = (FontHandle*)hf;
        uint32_t col = opt.night_mode && near_black(color) ? NIGHT_FG : to_argb(color);
        float y = pos.y + (pos.height - (std::ceil(h->m.ascent) + std::ceil(h->m.descent)));
        float adv = fonts.draw(*c, h->face, h->px * zs, (float)X(pos.x), (float)Y(y), text, col);
        int line = std::max(1, (int)zs);
        if (h->decoration & text_decoration_line_underline)
            c->fill_rect(X(pos.x), Y(y + h->m.ascent + 1), (int)std::ceil(adv), line, col);
        if (h->decoration & text_decoration_line_line_through)
            c->fill_rect(X(pos.x), Y(y + h->m.ascent - h->m.x_height / 2), (int)std::ceil(adv), line, col);
        if (h->decoration & text_decoration_line_overline)
            c->fill_rect(X(pos.x), Y(y), (int)std::ceil(adv), line, col);
    }
    pixel_t pt_to_px(float pt) const override { return pt * 96.0f / 72.0f; }
    pixel_t get_default_font_size() const override { return 16; }
    const char* get_default_font_name() const override { return "sans-serif"; }

    void draw_list_marker(uint_ptr hdc, const list_marker& m) override {
        Canvas* c = (Canvas*)hdc;
        uint32_t col = opt.night_mode && near_black(m.color) ? NIGHT_FG : to_argb(m.color);
        int cx = X(m.pos.x + m.pos.width / 2), cy = Y(m.pos.y + m.pos.height / 2);
        int r = std::max(2, L(m.pos.width / 2));
        switch (m.marker_type) {
            case list_style_type_circle:
                c->fill_circle(cx, cy, r, col);
                c->fill_circle(cx, cy, std::max(1, r - 1), opt.night_mode ? NIGHT_BG : 0xFFFFFFFF);
                break;
            case list_style_type_square:
                c->fill_rect(X(m.pos.x), Y(m.pos.y), L(m.pos.width), L(m.pos.height), col);
                break;
            case list_style_type_decimal:
            case list_style_type_lower_alpha:
            case list_style_type_upper_alpha:
            case list_style_type_lower_roman:
            case list_style_type_upper_roman: {
                std::string label;
                if (m.marker_type == list_style_type_decimal) label = std::to_string(m.index) + ".";
                else if (m.marker_type == list_style_type_lower_alpha) label = std::string(1, (char)('a' + (m.index - 1) % 26)) + ".";
                else if (m.marker_type == list_style_type_upper_alpha) label = std::string(1, (char)('A' + (m.index - 1) % 26)) + ".";
                else label = std::to_string(m.index) + ".";
                if (m.font) {
                    FontHandle* h = (FontHandle*)m.font;
                    float w = fonts.text_width(h->face, h->px, label.c_str());
                    float y = m.pos.y + m.pos.height / 2 - h->m.ascent * 0.6f;
                    fonts.draw(*c, h->face, h->px * zs, (float)X(m.pos.x + m.pos.width - w), (float)Y(y), label.c_str(),
                               col);
                }
                break;
            }
            case list_style_type_none:
                break;
            default:
                c->fill_circle(cx, cy, r, col);
        }
    }
    void load_image(const char* src, const char*, bool) override { image(src); }
    void get_image_size(const char* src, const char*, size& sz) override {
        auto img = image(src);
        if (img) {
            sz.width = (pixel_t)img->w * (img->w > opt.width ? 1.0f : 1.0f);
            sz.height = (pixel_t)img->h;
        } else {
            sz.width = sz.height = 0;
        }
    }
    void draw_image(uint_ptr hdc, const background_layer& layer, const std::string& url, const std::string&) override {
        Canvas* c = (Canvas*)hdc;
        auto img = image(url);
        if (!img) return;
        const position& b = layer.origin_box.width > 0 ? layer.origin_box : layer.border_box;
        c->push_clip(R(layer.clip_box));
        c->draw_image(*img, X(b.x), Y(b.y), (int)std::lround(b.width * zs), (int)std::lround(b.height * zs));
        c->pop_clip();
    }
    void draw_solid_fill(uint_ptr hdc, const background_layer& layer, const web_color& color) override {
        Canvas* c = (Canvas*)hdc;
        const position& b = layer.border_box;
        position cl = layer.clip_box;
        c->push_clip(R(cl));
        int radius = (int)(layer.border_radius.top_left_x * zs);
        uint32_t col = opt.night_mode && near_white(color) ? NIGHT_BG : to_argb(color);
        c->fill_round_rect(X(b.x), Y(b.y), L(b.width), L(b.height), radius, col);
        c->pop_clip();
    }
    void draw_gradient_fallback(uint_ptr hdc, const background_layer& layer, const background_layer::gradient_base& g) {
        if (g.color_points.empty()) return;
        web_color mid = g.color_points[g.color_points.size() / 2].color;
        draw_solid_fill(hdc, layer, mid);
    }
    void draw_linear_gradient(uint_ptr hdc, const background_layer& l, const background_layer::linear_gradient& g) override {
        draw_gradient_fallback(hdc, l, g);
    }
    void draw_radial_gradient(uint_ptr hdc, const background_layer& l, const background_layer::radial_gradient& g) override {
        draw_gradient_fallback(hdc, l, g);
    }
    void draw_conic_gradient(uint_ptr hdc, const background_layer& l, const background_layer::conic_gradient& g) override {
        draw_gradient_fallback(hdc, l, g);
    }
    void draw_borders(uint_ptr hdc, const borders& b, const position& p, bool) override {
        Canvas* c = (Canvas*)hdc;
        auto side = [&](const border& bd, int x, int y, int w, int h) {
            if (bd.width <= 0 || bd.style == border_style_none || bd.style == border_style_hidden) return;
            c->fill_rect(x, y, w, h, opt.night_mode && near_black(bd.color) ? NIGHT_FG : to_argb(bd.color));
        };
        int x = X(p.x), y = Y(p.y), w = L(p.width), h = L(p.height);
        side(b.top, x, y, w, L(b.top.width));
        side(b.bottom, x, y + h - L(b.bottom.width), w, L(b.bottom.width));
        side(b.left, x, y, L(b.left.width), h);
        side(b.right, x + w - L(b.right.width), y, L(b.right.width), h);
    }
    void set_caption(const char*) override {}
    void set_base_url(const char*) override {}
    void link(const std::shared_ptr<document>&, const element::ptr&) override {}
    void on_anchor_click(const char*, const element::ptr&) override {}
    void on_mouse_event(const element::ptr&, mouse_event) override {}
    void set_cursor(const char*) override {}
    void transform_text(string& text, text_transform tt) override {
        if (tt == text_transform_uppercase)
            for (auto& ch : text) ch = (char)toupper((unsigned char)ch);
        else if (tt == text_transform_lowercase)
            for (auto& ch : text) ch = (char)tolower((unsigned char)ch);
    }
    void import_css(string&, const string&, string&) override {}
    void set_clip(const position& pos, const border_radiuses&) override {
        clip_stack_canvas->push_clip(R(pos));
    }
    void del_clip() override { clip_stack_canvas->pop_clip(); }
    void get_viewport(position& vp) const override {
        vp.x = 0;
        vp.y = 0;
        vp.width = (pixel_t)layout_width();
        vp.height = (pixel_t)(opt.viewport_height / zoom);
    }
    element::ptr create_element(const char*, const string_map&, const std::shared_ptr<document>&) override {
        return nullptr;
    }
    void get_media_features(media_features& m) const override {
        m.type = media_type_screen;
        m.width = m.device_width = (pixel_t)layout_width();
        m.height = m.device_height = (pixel_t)(opt.viewport_height / zoom);
        m.color = 8;
        m.color_index = 0;
        m.monochrome = 0;
        m.resolution = 96;
    }
    void get_language(string& lang, string& culture) const override {
        lang = "en";
        culture = "";
    }

    Canvas* clip_stack_canvas = nullptr;
};

CardView::CardView(FontLib& fonts) : fonts_(fonts), container_(std::make_unique<CardContainer>(fonts)) {}
CardView::~CardView() = default;

static void find_answer_anchor(const element::ptr& el, int& y) {
    if (!el || y >= 0) return;
    const char* id = el->get_attr("id");
    if (id && std::string(id) == "answer") {
        y = (int)el->get_placement().y;
        return;
    }
    for (auto& ch : el->children()) find_answer_anchor(ch, y);
}

// ---------------------------------------------------------------- emoji
// The 3DS has no colour emoji font: emoji in a card's text become small
// bundled images (Twemoji, fetched by tools/fetch_emoji.py), where there's one.

static uint32_t utf8_at(const std::string& s, size_t i, size_t& len) {
    unsigned char c = (unsigned char)s[i];
    if (c < 0x80) { len = 1; return c; }
    int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : c >= 0xC0 ? 2 : 1;
    if (i + n > s.size()) { len = 1; return c; }
    uint32_t cp = n == 4 ? c & 7 : n == 3 ? c & 15 : c & 31;
    for (int k = 1; k < n; k++) cp = (cp << 6) | ((unsigned char)s[i + k] & 63);
    len = n;
    return cp;
}
static bool emoji_base(uint32_t c) {
    return (c >= 0x1F000 && c <= 0x1FAFF) || (c >= 0x2190 && c <= 0x21FF) || (c >= 0x2300 && c <= 0x23FF) ||
           (c >= 0x2600 && c <= 0x27BF) || (c >= 0x2B00 && c <= 0x2BFF) || c == 0x2934 || c == 0x2935 ||
           c == 0x3030 || c == 0x303D;
}
static bool regional(uint32_t c) { return c >= 0x1F1E6 && c <= 0x1F1FF; }

static bool file_exists(const std::string& path) {
    static std::mutex m;
    static std::unordered_map<std::string, bool> known;
    std::lock_guard<std::mutex> l(m);
    auto it = known.find(path);
    if (it != known.end()) return it->second;
    FILE* f = fopen(path.c_str(), "rb");
    if (f) fclose(f);
    return known[path] = f != nullptr;
}

std::string emoji_to_images(const std::string& html, const std::string& dir) {
    if (dir.empty()) return html;
    std::string out;
    out.reserve(html.size());
    bool in_tag = false;
    for (size_t i = 0; i < html.size();) {
        char ch = html[i];
        if (in_tag || ch == '<') {
            in_tag = ch != '>';
            if (ch == '<') in_tag = true;
            out += ch;
            i++;
            continue;
        }
        if ((unsigned char)ch < 0xE2) {
            out += ch;
            i++;
            continue;
        }
        size_t len;
        uint32_t c = utf8_at(html, i, len);
        std::vector<uint32_t> seq;
        size_t j = i;
        if (regional(c)) {
            size_t l2;
            uint32_t c2 = j + len < html.size() ? utf8_at(html, j + len, l2) : 0;
            if (regional(c2)) {
                seq = {c, c2};
                j += len + l2;
            }
        } else if (emoji_base(c)) {
            for (;;) {
                size_t l;
                uint32_t b = utf8_at(html, j, l);
                if (!emoji_base(b)) break;
                seq.push_back(b);
                j += l;
                if (j < html.size()) {
                    uint32_t v = utf8_at(html, j, l);
                    if (v == 0xFE0F) { seq.push_back(v); j += l; }
                }
                if (j < html.size()) {
                    uint32_t t = utf8_at(html, j, l);
                    if (t >= 0x1F3FB && t <= 0x1F3FF) { seq.push_back(t); j += l; }
                }
                if (j < html.size()) {
                    uint32_t z = utf8_at(html, j, l);
                    if (z == 0x200D) { seq.push_back(z); j += l; continue; }
                }
                break;
            }
        }
        if (seq.empty()) {
            out.append(html, i, len);
            i += len;
            continue;
        }
        bool zwj = std::find(seq.begin(), seq.end(), 0x200D) != seq.end();
        std::string name;
        char hex[16];
        for (uint32_t cp : seq) {
            if (cp == 0xFE0F && !zwj) continue;
            snprintf(hex, sizeof hex, "%s%x", name.empty() ? "" : "-", cp);
            name += hex;
        }
        name += ".png";
        if (file_exists(dir + "/" + name)) {
            out += "<img class=\"clamshell-emoji\" alt=\"\" src=\"clamshell-emoji/" + name + "\">";
        } else {
            out.append(html, i, j - i);  // no image for it: leave the text
        }
        i = j;
    }
    return out;
}

RenderTimes g_render_times;

static double now_ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

void CardView::lay_out() {
    double t0 = now_ms();
    doc_ = document::createFromString(html_, container_.get());
    double t1 = now_ms();
    doc_->render((pixel_t)container_->layout_width());
    g_render_times.parse_ms += t1 - t0;
    g_render_times.layout_ms += now_ms() - t1;
}

void CardView::drop_layout() {
    doc_.reset();
    container_->handles.clear();
}

void CardView::render(const std::string& body_html, const std::string& css, int ord, const CardViewOptions& opt) {
    double t0 = now_ms();
    drop_layout();
    container_->opt = opt;
    container_->zoom = opt.text_zoom > 0.1f ? opt.text_zoom : 1.0f;
    std::string body =
        emoji_to_images(render_mathjax_in_html(io_fallback(strip_scripts(body_html), opt.media_dir)), opt.emoji_dir);
    if (body.compare(0, 13, "<div id=\"qa\">") != 0) body = "<div id=\"qa\">" + body + "</div>";
    // "mobile" like AnkiDroid/AnkiMobile, so templates use their small-screen layout
    // Night colours go in style attributes too. (What once looked like a wrong cascade
    // on the 3DS was litehtml dropping !important declarations at random: see
    // css_token_type in css_tokenizer.h.)
    static const char* NIGHT_INLINE =
        " style=\"background-color: #2b2b2b !important; background-image: none !important; color: #e8e8e8 !important\"";
    html_ = std::string("<html class=\"mobile") + (opt.night_mode ? " night-mode\"" : "\"") +
                           (opt.night_mode ? NIGHT_INLINE : "") + "><head><style>" + std::string(BASE_CSS) + css + COMPAT_CSS +
                           (opt.reveal_hidden ? std::string(REVEAL_CSS) : std::string()) +
                           (opt.night_mode ? std::string(NIGHT_CSS) : std::string()) +
                           "</style></head><body class=\"card card" + std::to_string(ord + 1) +
                           (opt.night_mode ? " nightMode night_mode\"" + std::string(NIGHT_INLINE) : std::string("\"")) + ">" + body +
                           "</body></html>";
    g_render_times.prep_ms += now_ms() - t0;
    float zoom = container_->zoom;
    lay_out();
    auto& doc = doc_;
    double t3 = now_ms();
    int h = std::max((int)std::ceil(doc->height() * zoom), opt.viewport_height);
    h = std::min(h, opt.max_height);
    content_h_ = h;
    uint32_t bg = opt.night_mode ? rgba(0x2b, 0x2b, 0x2b) : 0xFFFFFFFF;
    canvas_.resize(opt.width, h, bg);
    container_->clip_stack_canvas = &canvas_;
    container_->zs = zoom;
    position clip(0, 0, (pixel_t)container_->layout_width(), (pixel_t)(h / zoom));
    doc->draw((uint_ptr)&canvas_, 0, 0, &clip);
    container_->zs = 1.0f;
    answer_y_ = -1;
    find_answer_anchor(doc->root(), answer_y_);
    if (answer_y_ >= 0) answer_y_ = (int)(answer_y_ * zoom);
    g_render_times.draw_ms += now_ms() - t3;
    drop_layout();
}

void CardView::draw_zoomed(Canvas& out, float scale, float src_x, float src_y) {
    if (html_.empty()) return;
    if (!doc_) lay_out();
    CardContainer& c = *container_;
    // src_x/src_y are canvas pixels; the layout is canvas / zoom
    float total = scale * c.zoom;
    c.zs = total;
    c.zx = src_x / c.zoom;
    c.zy = src_y / c.zoom;
    out.resize(out.width(), out.height(), c.opt.night_mode ? NIGHT_BG : 0xFFFFFFFF);
    Canvas* saved = c.clip_stack_canvas;
    c.clip_stack_canvas = &out;
    position clip(c.zx, c.zy, out.width() / total, out.height() / total);  // in layout pixels
    doc_->draw((uint_ptr)&out, 0, 0, &clip);
    c.clip_stack_canvas = saved;
    c.zs = 1.0f;
    c.zx = c.zy = 0.0f;
}

}  // namespace anki
