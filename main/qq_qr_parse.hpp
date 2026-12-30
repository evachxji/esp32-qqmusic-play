#pragma once
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace qq_qr {

constexpr int kMaxDim = 53; // up to QR version 8 + quiet zone

inline std::string lower_copy(std::string s)
{
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

// QQ ptqrlogin hash33: ptqrtoken uses seed=0; g_tk uses seed=5381.
inline uint32_t hash33(const std::string &s, uint32_t seed = 0)
{
    uint32_t h = seed;
    for (unsigned char c : s) h += (h << 5) + c;
    return h & 0x7fffffffu;
}

inline std::string trim(const std::string &s)
{
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// Decode JS escapes seen in ptuiCB URLs (\xHH, \/, \\).
inline std::string unescape_js_url(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char n = s[i + 1];
            if (n == 'x' && i + 3 < s.size()) {
                unsigned v = 0;
                bool ok = true;
                for (int k = 1; k <= 2; ++k) {
                    char h = s[i + 1 + k];
                    v <<= 4;
                    if (h >= '0' && h <= '9') v |= static_cast<unsigned>(h - '0');
                    else if (h >= 'a' && h <= 'f') v |= static_cast<unsigned>(h - 'a' + 10);
                    else if (h >= 'A' && h <= 'F') v |= static_cast<unsigned>(h - 'A' + 10);
                    else { ok = false; break; }
                }
                if (ok) { out += static_cast<char>(v); i += 3; continue; }
            }
            if (n == '/' || n == '\\' || n == ':') { out += n; ++i; continue; }
        }
        out += s[i];
    }
    return out;
}

struct PtuiCb {
    std::string code, url, msg;
};

inline PtuiCb parse_ptuicb(const std::string &body)
{
    PtuiCb r;
    size_t p = body.find("ptuiCB(");
    if (p == std::string::npos) return r;
    p += 7;
    std::vector<std::string> fields;
    while (p < body.size()) {
        while (p < body.size() && (body[p] == ',' || std::isspace(static_cast<unsigned char>(body[p])))) ++p;
        if (p >= body.size() || body[p] == ')') break;
        if (body[p] != '\'' && body[p] != '"') break;
        char q = body[p++];
        std::string f;
        while (p < body.size() && body[p] != q) {
            if (body[p] == '\\' && p + 1 < body.size() && body[p + 1] == q) { f += q; p += 2; continue; }
            f += body[p++];
        }
        if (p < body.size()) ++p;
        fields.push_back(f);
    }
    if (!fields.empty()) r.code = fields[0];
    if (fields.size() > 2) r.url = unescape_js_url(fields[2]);
    if (fields.size() > 4) r.msg = fields[4];
    return r;
}

inline uint8_t paeth_pred(uint8_t a, uint8_t b, uint8_t c)
{
    int p = static_cast<int>(a) + static_cast<int>(b) - static_cast<int>(c);
    int pa = std::abs(p - a), pb = std::abs(p - b), pc = std::abs(p - c);
    if (pa <= pb && pa <= pc) return a;
    return pb <= pc ? b : c;
}

// Extract module matrix from a 1-bit grayscale PNG's decompressed scanlines.
// In QQ ptqrshow output: bit value 1 = white, 0 = black module.
// Returns module count per side N (including quiet zone), or 0 on failure.
// grid receives N*N bytes (1 = black module, 0 = white).
inline int extract_grid_from_scanlines(const std::vector<uint8_t> &raw, int w, int h, std::vector<uint8_t> &grid)
{
    if (w < 21 || h != w || w > kMaxDim * 10) return 0;
    const size_t row_bytes = static_cast<size_t>((w + 7) / 8);
    const size_t stride = row_bytes + 1;
    if (raw.size() < stride * static_cast<size_t>(h)) return 0;

    std::vector<uint8_t> lines(row_bytes * static_cast<size_t>(h), 0);
    for (int y = 0; y < h; ++y) {
        uint8_t ft = raw[static_cast<size_t>(y) * stride];
        const uint8_t *src = &raw[static_cast<size_t>(y) * stride + 1];
        uint8_t *dst = &lines[static_cast<size_t>(y) * row_bytes];
        const uint8_t *prev = y > 0 ? &lines[static_cast<size_t>(y - 1) * row_bytes] : nullptr;
        for (size_t i = 0; i < row_bytes; ++i) {
            uint8_t a = i >= 1 ? dst[i - 1] : 0;
            uint8_t b = prev ? prev[i] : 0;
            uint8_t c = (prev && i >= 1) ? prev[i - 1] : 0;
            uint8_t v = src[i];
            switch (ft) {
            case 0: dst[i] = v; break;
            case 1: dst[i] = static_cast<uint8_t>(v + a); break;
            case 2: dst[i] = static_cast<uint8_t>(v + b); break;
            case 3: dst[i] = static_cast<uint8_t>(v + ((static_cast<int>(a) + b) >> 1)); break;
            case 4: dst[i] = static_cast<uint8_t>(v + paeth_pred(a, b, c)); break;
            default: return 0;
            }
        }
    }

    auto bit_at = [&](int x, int y) -> int {
        const uint8_t *row = &lines[static_cast<size_t>(y) * row_bytes];
        return (row[x >> 3] >> (7 - (x & 7))) & 1;
    };
    int bx = -1, by = -1;
    for (int y = 0; y < h && bx < 0; ++y) {
        for (int x = 0; x < w; ++x) {
            if (bit_at(x, y) == 0) { bx = x; by = y; break; }
        }
    }
    if (bx < 0) return 0;
    int run = 0;
    while (bx + run < w && bit_at(bx + run, by) == 0) ++run;
    // Top row of the top-left finder pattern is 7 modules wide.
    int pitch = (run % 7 == 0 && w % (run / 7) == 0) ? (run / 7) : run;
    if (pitch <= 0 || w % pitch != 0) return 0;
    int n = w / pitch;
    if (n < 15 || n > kMaxDim) return 0;

    grid.assign(static_cast<size_t>(n) * n, 0);
    for (int r = 0; r < n; ++r) {
        for (int c = 0; c < n; ++c) {
            int x = c * pitch + pitch / 2, y = r * pitch + pitch / 2;
            grid[static_cast<size_t>(r) * n + c] = (bit_at(x, y) == 0) ? 1 : 0;
        }
    }
    return n;
}

class CookieJarLite {
public:
    struct Item { std::string name, value, domain; };
    std::vector<Item> items;

    void add_set_cookie(const std::string &sc, const std::string &req_host)
    {
        size_t semi = sc.find(';');
        std::string pair = trim(semi == std::string::npos ? sc : sc.substr(0, semi));
        size_t eq = pair.find('=');
        if (eq == std::string::npos || eq == 0) return;
        std::string name = trim(pair.substr(0, eq));
        std::string val = trim(pair.substr(eq + 1));
        std::string dom = lower_copy(trim(req_host));
        bool expired = false;
        std::string attrs = semi == std::string::npos ? "" : lower_copy(sc.substr(semi + 1));
        size_t pos = 0;
        while (pos < attrs.size()) {
            size_t next = attrs.find(';', pos);
            std::string a = trim(attrs.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
            if (a.rfind("domain=", 0) == 0) {
                dom = lower_copy(trim(a.substr(7)));
                while (!dom.empty() && dom.front() == '.') dom.erase(dom.begin());
            } else if (a == "max-age=0" || a.rfind("max-age=-", 0) == 0) {
                expired = true;
            }
            if (next == std::string::npos) break;
            pos = next + 1;
        }
        if (val.size() >= 2 && val.front() == '"' && val.back() == '"') val = val.substr(1, val.size() - 2);
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].name == name && items[i].domain == dom) {
                if (val.empty() || expired) { items.erase(items.begin() + i); return; }
                items[i].value = val;
                return;
            }
        }
        if (val.empty() || expired) return;
        items.push_back({name, val, dom});
    }

    static bool domain_matches(const std::string &host_in, const std::string &dom)
    {
        std::string host = lower_copy(host_in);
        if (host == dom) return true;
        if (host.size() <= dom.size()) return false;
        return host.compare(host.size() - dom.size(), dom.size(), dom) == 0 &&
               host[host.size() - dom.size() - 1] == '.';
    }

    std::string header_for(const std::string &host) const
    {
        std::string out;
        for (const auto &it : items) {
            if (domain_matches(host, it.domain)) {
                if (!out.empty()) out += "; ";
                out += it.name + "=" + it.value;
            }
        }
        return out;
    }

    std::string get(const std::string &name) const
    {
        for (auto it = items.rbegin(); it != items.rend(); ++it) {
            if (it->name == name && !it->value.empty()) return it->value;
        }
        return "";
    }

    bool has_music_key() const { return !get("qm_keyst").empty() || !get("qqmusic_key").empty(); }

    // Cookie header for u.y.qq.com / y.qq.com musicu API (only qq.com subtree, excluding ptlogin2 hosts).
    std::string music_cookie_header() const
    {
        std::map<std::string, std::string> kv;
        for (const auto &it : items) {
            if (it.domain.find("ptlogin2") != std::string::npos) continue;
            if (it.domain != "qq.com" &&
                !(it.domain.size() > 7 && it.domain.compare(it.domain.size() - 7, 7, ".qq.com") == 0)) {
                continue;
            }
            kv[it.name] = it.value;
        }
        std::string out;
        for (const auto &kv_it : kv) {
            if (!out.empty()) out += "; ";
            out += kv_it.first + "=" + kv_it.second;
        }
        return out;
    }
};

inline std::string url_host(const std::string &url)
{
    size_t p = url.find("://");
    if (p == std::string::npos) return "";
    p += 3;
    size_t e = url.find_first_of("/:?", p);
    return lower_copy(url.substr(p, e == std::string::npos ? std::string::npos : e - p));
}

inline std::string resolve_url(const std::string &base, const std::string &loc_in)
{
    std::string loc = trim(loc_in);
    std::string out, find_amp = "&amp;";
    size_t ap = 0;
    while ((ap = loc.find(find_amp, ap)) != std::string::npos) loc.replace(ap, find_amp.size(), "&");
    if (loc.rfind("http://", 0) == 0 || loc.rfind("https://", 0) == 0) return loc;
    size_t sp = base.find("://");
    if (sp == std::string::npos) return "";
    size_t host_end = base.find('/', sp + 3);
    std::string origin = host_end == std::string::npos ? base : base.substr(0, host_end);
    if (!loc.empty() && loc.front() == '/') return origin + loc;
    if (host_end == std::string::npos) return origin + "/" + loc;
    size_t last_slash = base.rfind('/');
    if (last_slash < sp + 3) return origin + "/" + loc;
    return base.substr(0, last_slash + 1) + loc;
}

inline std::string url_decode(const std::string &s)
{
    std::string out;
    out.reserve(s.size());
    auto hexv = [](char h) -> int {
        if (h >= '0' && h <= '9') return h - '0';
        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
        if (h >= 'A' && h <= 'F') return h - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            int a = hexv(s[i + 1]), b = hexv(s[i + 2]);
            if (a >= 0 && b >= 0) { out += static_cast<char>((a << 4) | b); i += 2; continue; }
        }
        if (s[i] == '+') out += ' ';
        else out += s[i];
    }
    return out;
}

inline std::string query_param(const std::string &url, const std::string &key)
{
    size_t q = url.find_first_of("?#");
    if (q == std::string::npos) return "";
    size_t pos = q + 1;
    while (pos <= url.size()) {
        size_t next = url.find_first_of("&;#", pos);
        std::string kv = url.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
        size_t eq = kv.find('=');
        if (eq != std::string::npos && kv.substr(0, eq) == key) return url_decode(kv.substr(eq + 1));
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return "";
}

// Parse <input name="api_choose" value="..."> values from QQ Connect AuthorizePage HTML.
inline std::vector<std::string> parse_api_choose_values(const std::string &html)
{
    std::vector<std::string> out;
    size_t pos = 0;
    while ((pos = html.find("<input", pos)) != std::string::npos) {
        size_t end = html.find('>', pos);
        if (end == std::string::npos) break;
        std::string tag = html.substr(pos, end - pos);
        pos = end + 1;
        if (tag.find("api_choose") == std::string::npos) continue;
        size_t v = tag.find("value=");
        if (v == std::string::npos) continue;
        v += 6;
        std::string val;
        if (v < tag.size() && (tag[v] == '"' || tag[v] == '\'')) {
            char q = tag[v++];
            size_t e = tag.find(q, v);
            val = tag.substr(v, e == std::string::npos ? std::string::npos : e - v);
        } else {
            size_t e = v;
            while (e < tag.size() && !std::isspace(static_cast<unsigned char>(tag[e])) && tag[e] != '/') ++e;
            val = tag.substr(v, e - v);
        }
        if (!val.empty()) out.push_back(val);
    }
    return out;
}

// Find OAuth authorization code in URL or HTML/JS body.
inline std::string extract_code(const std::string &url, const std::string &body)
{
    std::string c = query_param(url, "code");
    if (!c.empty() && c.size() < 64) return c;
    std::string b = unescape_js_url(body);
    const std::string pats[] = {"\"code\":\"", "\"code\": \"", "code=", "code%3D"};
    for (const std::string &pat : pats) {
        size_t p = b.find(pat);
        if (p == std::string::npos) continue;
        p += pat.size();
        std::string v;
        while (p < b.size() && ((b[p] >= 'a' && b[p] <= 'z') || (b[p] >= 'A' && b[p] <= 'Z') ||
                                (b[p] >= '0' && b[p] <= '9') || b[p] == '-' || b[p] == '_')) {
            v += b[p++];
        }
        if (v.size() >= 8 && v.size() <= 64) {
            if (pat.find('%') != std::string::npos) v = url_decode(v);
            return v;
        }
    }
    return "";
}


// Decode XML entities (named + numeric) for UPnP SOAP fields and embedded DIDL XML.
inline std::string xml_unescape(const std::string &in)
{
    std::string out;
    out.reserve(in.size());
    auto hexv = [](char h) -> int {
        if (h >= '0' && h <= '9') return h - '0';
        if (h >= 'a' && h <= 'f') return h - 'a' + 10;
        if (h >= 'A' && h <= 'F') return h - 'A' + 10;
        return -1;
    };
    auto put_utf8 = [&](unsigned cp) {
        if (cp < 0x80) out += static_cast<char>(cp);
        else if (cp < 0x800) { out += static_cast<char>(0xC0 | (cp >> 6)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
        else { out += static_cast<char>(0xE0 | (cp >> 12)); out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F)); out += static_cast<char>(0x80 | (cp & 0x3F)); }
    };
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '&') {
            size_t semi = in.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                std::string ent = in.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out += '&'; i = semi; continue; }
                if (ent == "lt") { out += '<'; i = semi; continue; }
                if (ent == "gt") { out += '>'; i = semi; continue; }
                if (ent == "quot") { out += '"'; i = semi; continue; }
                if (ent == "apos") { out += '\''; i = semi; continue; }
                if (ent.size() > 1 && ent[0] == '#') {
                    unsigned cp = 0;
                    bool ok = true;
                    if (ent[1] == 'x' || ent[1] == 'X') {
                        for (size_t k = 2; k < ent.size(); ++k) { int v = hexv(ent[k]); if (v < 0) { ok = false; break; } cp = (cp << 4) | static_cast<unsigned>(v); }
                    } else {
                        for (size_t k = 1; k < ent.size(); ++k) { char c = ent[k]; if (c < '0' || c > '9') { ok = false; break; } cp = cp * 10 + static_cast<unsigned>(c - '0'); }
                    }
                    if (ok && cp > 0 && cp < 0x10000) { put_utf8(cp); i = semi; continue; }
                }
            }
        }
        out += in[i];
    }
    return out;
}

// Extract inner text of an exact tag name (<tag> or <tag attr="...">), avoiding prefix collisions.
inline std::string xml_tag_text(const std::string &xml, const std::string &tag)
{
    std::string open = "<" + tag;
    size_t pos = 0;
    while ((pos = xml.find(open, pos)) != std::string::npos) {
        size_t after = pos + open.size();
        if (after < xml.size() && (xml[after] == '>' || std::isspace(static_cast<unsigned char>(xml[after])))) {
            size_t gt = xml.find('>', after);
            if (gt == std::string::npos) return "";
            if (gt > pos && xml[gt - 1] == '/') { pos = gt + 1; continue; }
            std::string close = "</" + tag + ">";
            size_t cpos = xml.find(close, gt + 1);
            if (cpos == std::string::npos) return "";
            return xml.substr(gt + 1, cpos - (gt + 1));
        }
        pos = after;
    }
    return "";
}

struct TrackDidlInfo {
    std::string title, artist, res;
};

// raw_meta is TrackMetaData (XML-escaped DIDL). Unescape to DIDL then pull dc:title / creator / res.
inline TrackDidlInfo parse_didl_meta(const std::string &raw_meta)
{
    TrackDidlInfo info;
    if (raw_meta.empty()) return info;
    std::string d = xml_unescape(raw_meta);
    if (d.find('<') == std::string::npos) d = xml_unescape(d);
    info.title = xml_unescape(xml_tag_text(d, "dc:title"));
    if (info.title.empty()) info.title = xml_unescape(xml_tag_text(d, "title"));
    info.artist = xml_unescape(xml_tag_text(d, "dc:creator"));
    if (info.artist.empty()) info.artist = xml_unescape(xml_tag_text(d, "upnp:artist"));
    if (info.artist.empty()) info.artist = xml_unescape(xml_tag_text(d, "creator"));
    info.res = xml_unescape(xml_tag_text(d, "res"));
    return info;
}

// Filename portion of a URL (after last '/', before '?' or '#').
inline std::string url_stem(const std::string &url)
{
    size_t slash = url.rfind('/');
    size_t start = slash == std::string::npos ? 0 : slash + 1;
    size_t end = url.find_first_of("?#", start);
    return url.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

// Persisted per-track fingerprint: stem|title|artist (updated only on track change).
inline std::string make_track_sig(const std::string &url, const std::string &title, const std::string &artist)
{
    return url_stem(url) + "|" + title + "|" + artist;
}

inline bool split_track_sig(const std::string &sig, std::string &stem, std::string &title, std::string &artist)
{
    size_t a = sig.find('|');
    if (a == std::string::npos) return false;
    size_t b = sig.find('|', a + 1);
    if (b == std::string::npos) { title = sig.substr(a + 1); artist.clear(); stem = sig.substr(0, a); return !title.empty() || !stem.empty(); }
    stem = sig.substr(0, a);
    title = sig.substr(a + 1, b - a - 1);
    artist = sig.substr(b + 1);
    return !stem.empty() || !title.empty();
}

inline bool track_sig_matches(const std::string &sig, const std::string &track_uri,
                              const std::string &speaker_res, const std::string &speaker_title)
{
    std::string stem, title, artist;
    if (!split_track_sig(sig, stem, title, artist)) return false;
    if (!stem.empty() && (track_uri.find(stem) != std::string::npos || speaker_res.find(stem) != std::string::npos)) return true;
    if (!title.empty() && speaker_title == title) return true;
    return false;
}

} // namespace qq_qr
