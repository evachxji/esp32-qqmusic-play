#include "qq_qr_login.hpp"
#include "qq_qr_parse.hpp"
#include "music_cast_util.hpp"

#include <chrono>
#include <cstring>
#include <mutex>
#include <vector>

#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "esp_partition.h"
#include "zlib.h"

namespace {

constexpr char TAG[] = "qq_qr";
constexpr char UA[] = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/131.0.0.0 Safari/537.36";
constexpr char S_URL[] = "https://graph.qq.com/oauth2.0/login_jump";
constexpr char XUI_REFERER[] = "https://xui.ptlogin2.qq.com/";
constexpr char NVS_NS[] = "qq_fav";
constexpr char NVS_KEY[] = "cookie";
constexpr uint32_t QR_TTL_MS = 180000; // 3-minute local QR refresh

std::mutex s_mtx;
qq_qr::UiState s_ui;
std::vector<uint8_t> s_grid;

void set_stage(qq_qr::Stage st)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    s_ui.stage = st;
}

void set_grid(const std::vector<uint8_t> &grid, int n)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    s_grid = grid;
    s_ui.qr_n = n;
    ++s_ui.qr_seq;
    s_ui.stage = qq_qr::Stage::kWaiting;
}

uint32_t now_ms()
{
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

void sleep_ms(uint32_t ms, const std::atomic<bool> &stop_flag)
{
    uint32_t left = ms;
    while (left > 0 && !stop_flag.load()) {
        uint32_t step = left > 100 ? 100 : left;
        vTaskDelay(pdMS_TO_TICKS(step));
        left -= step;
    }
}

struct ReqOut {
    int status = -1;
    std::string body;
    std::string location;
};

struct CbCtx {
    qq_qr::CookieJarLite *jar;
    std::string host;
    std::string *location;
};

esp_err_t on_http_event(esp_http_client_event_t *evt)
{
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->user_data && evt->header_key && evt->header_value) {
        auto *ctx = static_cast<CbCtx *>(evt->user_data);
        std::string k = qq_qr::lower_copy(evt->header_key);
        if (k == "set-cookie" && ctx->jar) {
            ctx->jar->add_set_cookie(evt->header_value, ctx->host);
        } else if (k == "location" && ctx->location) {
            *ctx->location = evt->header_value;
        }
    }
    return ESP_OK;
}

ReqOut http_req(const std::string &url, const std::string &cookie_hdr, const std::string &referer,
                const std::string &post_body, qq_qr::CookieJarLite *jar, size_t body_cap = 65536, const char *origin = "https://y.qq.com")
{
    ReqOut out;
    uint32_t t_start_ms = now_ms();
    std::string host = qq_qr::url_host(url);
    CbCtx cbctx{jar, host, &out.location};

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = post_body.empty() ? HTTP_METHOD_GET : HTTP_METHOD_POST;
    cfg.timeout_ms = 12000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 2048;
    cfg.crt_bundle_attach = esp_crt_bundle_attach;
    cfg.disable_auto_redirect = true;
    cfg.event_handler = on_http_event;
    cfg.user_data = &cbctx;

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return out;
    esp_http_client_set_header(client, "User-Agent", UA);
    if (!referer.empty()) esp_http_client_set_header(client, "Referer", referer.c_str());
    if (!cookie_hdr.empty()) esp_http_client_set_header(client, "Cookie", cookie_hdr.c_str());
    if (!post_body.empty()) {
        esp_http_client_set_header(client, "Content-Type", "application/x-www-form-urlencoded");
        esp_http_client_set_header(client, "Origin", origin);
    }

    esp_err_t open_err = esp_http_client_open(client, static_cast<int>(post_body.size()));
    if (open_err == ESP_OK) {
        if (!post_body.empty()) {
            int off = 0, total = static_cast<int>(post_body.size());
            while (off < total) {
                int w = esp_http_client_write(client, post_body.data() + off, total - off);
                if (w <= 0) break;
                off += w;
            }
        }
        esp_http_client_fetch_headers(client);
        out.status = esp_http_client_get_status_code(client);
        char chunk[2048];
        while (out.body.size() < body_cap) {
            size_t room = body_cap - out.body.size();
            int want = room > sizeof(chunk) ? static_cast<int>(sizeof(chunk)) : static_cast<int>(room);
            int n = esp_http_client_read(client, chunk, want);
            if (n <= 0) break;
            out.body.append(chunk, n);
        }
        if (out.location.empty()) {
            char *loc = nullptr;
            if (esp_http_client_get_header(client, "Location", &loc) == ESP_OK && loc) out.location = loc;
        }
    } else {
        ESP_LOGW(TAG, "HTTP open failed for %s err=%s dur=%ums", host.c_str(), esp_err_to_name(open_err), (unsigned)(now_ms() - t_start_ms));
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    uint32_t dur_ms = now_ms() - t_start_ms;
    if (dur_ms > 4000) ESP_LOGW(TAG, "slow HTTP %s status=%d dur=%ums", host.c_str(), out.status, (unsigned)dur_ms);
    return out;
}

struct PollCtx {
    qq_qr::CookieJarLite *jar;
    std::string host;
    std::string body;
};

esp_err_t on_poll_event(esp_http_client_event_t *evt)
{
    auto *ctx = static_cast<PollCtx *>(evt ? evt->user_data : nullptr);
    if (!ctx) return ESP_OK;
    if (evt->event_id == HTTP_EVENT_ON_HEADER && evt->header_key && evt->header_value) {
        if (qq_qr::lower_copy(evt->header_key) == "set-cookie" && ctx->jar) {
            ctx->jar->add_set_cookie(evt->header_value, ctx->host);
        }
    } else if (evt->event_id == HTTP_EVENT_ON_DATA && evt->data && evt->data_len > 0) {
        if (ctx->body.size() < 16384) ctx->body.append(static_cast<const char *>(evt->data), evt->data_len);
    }
    return ESP_OK;
}

// Persistent HTTPS poller: reuses one handle via esp_http_client_perform() so the TLS connection
// is reused between polls instead of doing a full handshake every 2 seconds.
class QrPoller {
public:
    QrPoller() = default;
    QrPoller(const QrPoller &) = delete;
    QrPoller &operator=(const QrPoller &) = delete;
    ~QrPoller() { close(); }

    void close()
    {
        if (h_) { esp_http_client_cleanup(h_); h_ = nullptr; }
    }

    ReqOut poll(const std::string &url, const std::string &cookie_hdr, qq_qr::CookieJarLite *jar)
    {
        ReqOut out;
        if (!h_) {
            pctx_ = {jar, "xui.ptlogin2.qq.com", ""};
            esp_http_client_config_t cfg = {};
            cfg.url = url.c_str();
            cfg.method = HTTP_METHOD_GET;
            cfg.timeout_ms = 10000;
            cfg.buffer_size = 4096;
            cfg.crt_bundle_attach = esp_crt_bundle_attach;
            cfg.disable_auto_redirect = true;
            cfg.keep_alive_enable = true;
            cfg.event_handler = on_poll_event;
            cfg.user_data = &pctx_;
            h_ = esp_http_client_init(&cfg);
            if (!h_) return out;
            esp_http_client_set_header(h_, "User-Agent", UA);
            esp_http_client_set_header(h_, "Referer", XUI_REFERER);
        }
        pctx_.jar = jar;
        pctx_.host = "xui.ptlogin2.qq.com";
        pctx_.body.clear();
        esp_http_client_set_url(h_, url.c_str());
        esp_http_client_set_header(h_, "Cookie", cookie_hdr.c_str());

        uint32_t t0 = now_ms();
        esp_err_t err = esp_http_client_perform(h_);
        uint32_t dur = now_ms() - t0;
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "poll perform err=%s dur=%ums (reset handle)", esp_err_to_name(err), (unsigned)dur);
            close();
            return out;
        }
        out.status = esp_http_client_get_status_code(h_);
        out.body = std::move(pctx_.body);
        pctx_.body.clear();
        if (dur > 2000) ESP_LOGW(TAG, "slow poll dur=%ums status=%d", (unsigned)dur, out.status);
        return out;
    }

private:
    esp_http_client_handle_t h_ = nullptr;
    PollCtx pctx_{};
};

uint32_t be32(const uint8_t *p)
{
    return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}

int decode_qr_grid(const std::string &png, std::vector<uint8_t> &grid)
{
    const uint8_t *d = reinterpret_cast<const uint8_t *>(png.data());
    size_t len = png.size();
    if (len < 33 || std::memcmp(d, "\x89PNG\r\n\x1a\n", 8) != 0) return 0;
    int w = 0, h = 0, bitdepth = 0, ctype = 0, interlace = 0;
    std::vector<uint8_t> idat;
    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = be32(d + pos);
        if (pos + 12 + clen > len) break;
        const uint8_t *ctype_p = d + pos + 4;
        const uint8_t *data = d + pos + 8;
        if (std::memcmp(ctype_p, "IHDR", 4) == 0 && clen >= 13) {
            w = static_cast<int>(be32(data));
            h = static_cast<int>(be32(data + 4));
            bitdepth = data[8];
            ctype = data[9];
            interlace = data[12];
        } else if (std::memcmp(ctype_p, "IDAT", 4) == 0) {
            idat.insert(idat.end(), data, data + clen);
        }
        pos += 12 + clen;
    }
    if (w <= 0 || h != w || bitdepth != 1 || (ctype != 0 && ctype != 3) || interlace != 0 || idat.empty()) {
        ESP_LOGW(TAG, "unexpected PNG format w=%d h=%d bd=%d ct=%d", w, h, bitdepth, ctype);
        return 0;
    }
    size_t raw_cap = static_cast<size_t>((w + 7) / 8 + 1) * h;
    std::vector<uint8_t> raw(raw_cap);
    uLongf dst_len = static_cast<uLongf>(raw_cap);
    if (uncompress(raw.data(), &dst_len, idat.data(), static_cast<uLongf>(idat.size())) != Z_OK || dst_len < raw_cap) {
        ESP_LOGW(TAG, "zlib uncompress failed");
        return 0;
    }
    raw.resize(static_cast<size_t>(dst_len));
    return qq_qr::extract_grid_from_scanlines(raw, w, h, grid);
}

std::string build_ptqrlogin_url(const std::string &qrsig)
{
    char act[64];
    std::snprintf(act, sizeof(act), "0-0-%llu", (unsigned long long)(1700000000000ULL + (now_ms() % 1000000000ULL)));
    std::string q = "?u1=" + music_cast::url_encode(S_URL) +
        "&ptqrtoken=" + std::to_string(qq_qr::hash33(qrsig, 0)) +
        "&ptredirect=0&h=1&t=1&g=1&from_ui=1&ptlang=2052&action=" + act +
        "&js_ver=26111016&js_type=1&login_sig=&pt_uistyle=40&aid=716027609&daid=383&pt_3rd_aid=100497308";
    return std::string("https://xui.ptlogin2.qq.com/ssl/ptqrlogin") + q;
}

// Follow login redirect chain to collect QQ cookies + OAuth code, then exchange for music cookies.
std::string exchange_for_cookie(qq_qr::CookieJarLite &jar, const std::string &start_url,
                                const std::atomic<bool> &stop_flag)
{
    // Step 1: follow check_sig chain to obtain p_skey on qq.com / graph.qq.com domains.
    std::string cur = start_url.empty() ? S_URL : start_url;
    for (int hop = 0; hop < 8 && !stop_flag.load() && !cur.empty(); ++hop) {
        std::string cookie_hdr = jar.header_for(qq_qr::url_host(cur));
        ReqOut r = http_req(cur, cookie_hdr, "https://graph.qq.com/", "", &jar, 32768);
        ESP_LOGI(TAG, "check_sig hop %d status=%d url=%s loc=%s", hop, r.status,
                 cur.substr(0, 100).c_str(), r.location.substr(0, 100).c_str());
        if (r.status != 301 && r.status != 302 && r.status != 303 && r.status != 307 && r.status != 308) break;
        if (r.location.empty()) break;
        std::string next = qq_qr::resolve_url(cur, r.location);
        // Stop following once we reach bare login_jump (its 200 body is only postMessage html).
        if (next.find("graph.qq.com/oauth2.0/login_jump") != std::string::npos) break;
        cur = next;
    }

    std::string pskey = jar.get("p_skey");
    if (pskey.empty()) {
        ESP_LOGW(TAG, "p_skey missing after check_sig");
        return "";
    }

    // Step 2: replicate QQ Connect Q.agree() form POST to graph.qq.com/oauth2.0/authorize.
    const std::string redir_uri = "https://y.qq.com/portal/wx_redirect.html?login_type=1&surl=https%3A%2F%2Fy.qq.com%2F";
    uint32_t gtk = qq_qr::hash33(pskey, 5381);

    auto make_form = [&](const std::string &openapi, const char *upd_auth) -> std::string {
        char auth_time[32];
        std::snprintf(auth_time, sizeof(auth_time), "%llu",
                      (unsigned long long)(1700000000000ULL + (now_ms() % 1000000000ULL)));
        std::vector<std::pair<std::string, std::string>> fields = {
            {"response_type", "code"}, {"client_id", "100497308"}, {"redirect_uri", redir_uri},
            {"scope", "get_user_info"}, {"state", "state"}, {"switch", ""},
            {"from_ptlogin", "1"}, {"src", "1"}, {"update_auth", upd_auth},
            {"openapi", openapi}, {"g_tk", std::to_string(gtk)}, {"auth_time", auth_time}, {"ui", ""},
        };
        std::string body;
        for (const auto &kv : fields) {
            if (!body.empty()) body += "&";
            body += music_cast::url_encode(kv.first) + "=" + music_cast::url_encode(kv.second);
        }
        return body;
    };

    std::string cookie_hdr = jar.header_for("graph.qq.com");
    if (cookie_hdr.find("p_skey=") == std::string::npos) cookie_hdr += "; p_skey=" + pskey;
    std::string uin_ck = jar.get("uin");
    if (!uin_ck.empty() && cookie_hdr.find("uin=") == std::string::npos) cookie_hdr += "; uin=" + uin_ck;

    std::string code;
    std::string next_form_openapi = "#";
    std::string next_upd = "0";
    std::string cur_url = "https://graph.qq.com/oauth2.0/authorize";
    bool cur_post = true;

    for (int step = 0; step < 12 && !stop_flag.load() && code.empty(); ++step) {
        ReqOut ar;
        if (cur_post) {
            std::string fb = make_form(next_form_openapi, next_upd.c_str());
            ar = http_req("https://graph.qq.com/oauth2.0/authorize", cookie_hdr,
                          "https://graph.qq.com/oauth2.0/show?which=Login&display=pc", fb, &jar, 49152, "https://graph.qq.com");
            cur_post = false;
        } else {
            ar = http_req(cur_url, jar.header_for(qq_qr::url_host(cur_url)), "https://graph.qq.com/", "", &jar, 49152);
        }

        code = qq_qr::extract_code(ar.location, ar.body);
        if (code.empty()) code = qq_qr::extract_code(cur_url, "");
        ESP_LOGI(TAG, "auth step %d status=%d loc=%s code_len=%u", step, ar.status,
                 ar.location.substr(0, 120).c_str(), (unsigned)code.size());
        if (!code.empty()) break;

        bool is_redir = (ar.status == 301 || ar.status == 302 || ar.status == 303 || ar.status == 307 || ar.status == 308);
        if (is_redir && !ar.location.empty()) {
            std::string next = qq_qr::resolve_url(cur_url.empty() ? "https://graph.qq.com/oauth2.0/authorize" : cur_url, ar.location);
            if (next.find("which=AuthorizePage") != std::string::npos) {
                // Fetch consent page to read api_choose values, then auto-submit consent form once.
                ReqOut pg = http_req(next, jar.header_for(qq_qr::url_host(next)), "https://graph.qq.com/", "", &jar, 65536);
                auto vals = qq_qr::parse_api_choose_values(pg.body);
                std::string open_joined = "#";
                if (!vals.empty()) {
                    open_joined.clear();
                    for (size_t i = 0; i < vals.size(); ++i) { if (i) open_joined += "_"; open_joined += vals[i]; }
                }
                ESP_LOGI(TAG, "AuthorizePage consent api_choose count=%u openapi=%s",
                         (unsigned)vals.size(), open_joined.substr(0, 80).c_str());
                next_form_openapi = open_joined;
                next_upd = "1";
                cur_post = true;
            } else if (next.find("y.qq.com") != std::string::npos || next.find("code=") != std::string::npos) {
                code = qq_qr::query_param(next, "code");
                if (!code.empty()) break;
                cur_url = next;
                cur_post = false;
            } else {
                cur_url = next;
                cur_post = false;
            }
        } else {
            // Non-redirect page: if it contains api_choose inputs, submit consent directly.
            auto vals = qq_qr::parse_api_choose_values(ar.body);
            if (!vals.empty()) {
                std::string open_joined;
                for (size_t i = 0; i < vals.size(); ++i) { if (i) open_joined += "_"; open_joined += vals[i]; }
                next_form_openapi = open_joined;
                next_upd = "1";
                cur_post = true;
            } else {
                ESP_LOGW(TAG, "authorize non-redirect body=%s", ar.body.substr(0, 200).c_str());
                break;
            }
        }
    }
    if (code.empty()) {
        ESP_LOGW(TAG, "no OAuth code from authorize POST");
        return "";
    }

    // Step 3: exchange code for y.qq.com music cookies via QQConnectLogin.LoginServer.QQLogin.
    jar.add_set_cookie("login_type=1; Path=/; Domain=.qq.com", "y.qq.com");
    std::string tk = jar.get("p_skey");
    if (tk.empty()) tk = jar.get("skey");
    gtk = qq_qr::hash33(tk, 5381);

    std::string body = std::string("{\"comm\":{\"g_tk\":") + std::to_string(gtk) +
        ",\"platform\":\"yqq\",\"ct\":24,\"cv\":0},\"req\":{\"module\":\"QQConnectLogin.LoginServer\"," +
        "\"method\":\"QQLogin\",\"param\":{\"code\":\"" + music_cast::json_escape(code) + "\"}}}";

    const std::string ex_url = "https://u.y.qq.com/cgi-bin/musicu.fcg";
    for (int attempt = 0; attempt < 3 && !stop_flag.load(); ++attempt) {
        std::string mck = jar.header_for("u.y.qq.com");
        std::string ps_now = jar.get("p_skey");
        if (!ps_now.empty() && mck.find("p_skey=") == std::string::npos) mck += "; p_skey=" + ps_now;
        std::string sk = jar.get("skey");
        if (!sk.empty() && mck.find("skey=") == std::string::npos) mck += "; skey=" + sk;
        if (mck.find("uin=") == std::string::npos && !uin_ck.empty()) mck += "; uin=" + uin_ck;

        ReqOut pr = http_req(ex_url, mck, "https://y.qq.com/portal/wx_redirect.html?login_type=1", body, &jar, 32768);
        ESP_LOGI(TAG, "QQLogin status=%d resp=%s", pr.status, pr.body.substr(0, 300).c_str());

        if (!jar.has_music_key()) {
            for (const char *key : {"\"qm_keyst\":\"", "\"qqmusic_key\":\"", "\"musickey\":\""}) {
                size_t p = pr.body.find(key);
                if (p != std::string::npos) {
                    p += std::strlen(key);
                    size_t e = pr.body.find('"', p);
                    if (e != std::string::npos && e > p) {
                        jar.add_set_cookie(std::string("qm_keyst=") + pr.body.substr(p, e - p) + "; Domain=.y.qq.com", "u.y.qq.com");
                        break;
                    }
                }
            }
        }
        if (jar.has_music_key()) break;
        sleep_ms(1000, stop_flag);
    }

    std::string ck = jar.music_cookie_header();
    std::string uin = music_cast::extract_uin(ck.c_str());
    if (uin == "0") {
        std::string u = jar.get("uin");
        std::string digits;
        for (char c : u) if (c >= '0' && c <= '9') digits += c;
        if (digits.empty()) { for (char c : uin_ck) if (c >= '0' && c <= '9') digits += c; }
        if (!digits.empty() && digits != "0") {
            ck += "; uin=" + digits;
            uin = digits;
        }
    }
    if (uin == "0" || !jar.has_music_key()) {
        ESP_LOGW(TAG, "incomplete music cookie (uin=%s key=%d)", uin.c_str(), jar.has_music_key());
        return "";
    }
    ESP_LOGI(TAG, "candidate music cookie assembled (%u bytes)", (unsigned)ck.size());
    return ck;
}

} // namespace

namespace qq_qr {

UiState ui_state()
{
    std::lock_guard<std::mutex> lk(s_mtx);
    return s_ui;
}

bool copy_grid(uint8_t *dst, size_t dst_cap)
{
    std::lock_guard<std::mutex> lk(s_mtx);
    size_t need = static_cast<size_t>(s_ui.qr_n) * s_ui.qr_n;
    if (!dst || dst_cap < need || s_grid.size() != need) return false;
    std::memcpy(dst, s_grid.data(), need);
    return true;
}

bool ensure_nvs_rw()
{
    static std::mutex nvs_mtx;
    static bool ready = false;
    std::lock_guard<std::mutex> lk(nvs_mtx);
    if (ready) return true;
    auto *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
    if (!part) { ESP_LOGW(TAG, "nvs partition not found"); return false; }
    // power.cpp mounted "nvs" read-only only to read WiFi credentials at boot and closed its handle.
    // Deinit only frees RAM structures (zero flash erase/write). WiFi still uses WIFI_STORAGE_RAM.
    nvs_flash_deinit_partition("nvs");
    static esp_partition_t rw_part = *part;
    rw_part.readonly = false;
    esp_err_t err = nvs_flash_init_partition_ptr(&rw_part);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs re-init RW failed: %s", esp_err_to_name(err));
        return false;
    }
    ready = true;
    ESP_LOGI(TAG, "NVS qq_fav read-write mount ready (flash untouched)");
    return true;
}

std::string load_saved_cookie()
{
    if (!ensure_nvs_rw()) return "";
    nvs_handle_t h = 0;
    esp_err_t oerr = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (oerr != ESP_OK) {
        ESP_LOGW(TAG, "NVS open qq_fav RO err=%s", esp_err_to_name(oerr));
        return "";
    }
    size_t len = 0;
    std::string out;
    if (nvs_get_str(h, NVS_KEY, nullptr, &len) == ESP_OK && len > 40 && len < 3900) {
        out.resize(len);
        if (nvs_get_str(h, NVS_KEY, out.data(), &len) == ESP_OK) {
            out.resize(std::strlen(out.c_str()));
        } else {
            out.clear();
        }
    }
    nvs_close(h);
    if (out.find("uin=") == std::string::npos ||
        (out.find("qm_keyst=") == std::string::npos && out.find("qqmusic_key=") == std::string::npos)) {
        return "";
    }
    return out;
}

bool save_cookie(const std::string &cookie)
{
    if (cookie.size() < 20 || cookie.size() >= 3900) return false;
    if (!ensure_nvs_rw()) { ESP_LOGW(TAG, "save_cookie aborted: NVS not RW"); return false; }
    nvs_handle_t h = 0;
    esp_err_t oerr = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (oerr != ESP_OK) {
        ESP_LOGW(TAG, "NVS open qq_fav RW err=%s", esp_err_to_name(oerr));
        return false;
    }
    esp_err_t err = nvs_set_str(h, NVS_KEY, cookie.c_str());
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "cookie save to NVS result=%d len=%u", (int)err, (unsigned)cookie.size());
    return err == ESP_OK;
}

bool save_pref_u8(const char *key, uint8_t val)
{
    if (!ensure_nvs_rw()) return false;
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_u8(h, key, val);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

bool load_pref_u8(const char *key, uint8_t *out_val)
{
    if (!out_val || !ensure_nvs_rw()) return false;
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return false;
    bool ok = (nvs_get_u8(h, key, out_val) == ESP_OK);
    nvs_close(h);
    return ok;
}

bool save_str(const char *key, const std::string &val)
{
    if (!key || !*key || val.size() >= 3800 || !ensure_nvs_rw()) return false;
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return false;
    esp_err_t err = nvs_set_str(h, key, val.c_str());
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err == ESP_OK;
}

std::string load_str(const char *key)
{
    if (!key || !*key || !ensure_nvs_rw()) return "";
    nvs_handle_t h = 0;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) != ESP_OK) return "";
    size_t len = 0;
    std::string out;
    if (nvs_get_str(h, key, nullptr, &len) == ESP_OK && len >= 2 && len < 3800) {
        out.resize(len);
        if (nvs_get_str(h, key, out.data(), &len) == ESP_OK) out.resize(std::strlen(out.c_str()));
        else out.clear();
    }
    nvs_close(h);
    return out;
}

std::string run_login(const std::atomic<bool> &stop_flag, VerifyFn verify)
{
    set_stage(Stage::kFetchingQr);
    while (!stop_flag.load()) {
        CookieJarLite jar;
        ESP_LOGI(TAG, "fetching new QR from ptqrshow...");
        std::string qurl = std::string("https://xui.ptlogin2.qq.com/ssl/ptqrshow?appid=716027609&e=2&l=M&s=3&d=72&v=4") +
            "&t=" + std::to_string(esp_random() % 1000000) + "&daid=383&pt_3rd_aid=100497308&u1=" +
            music_cast::url_encode(S_URL);
        ReqOut qr = http_req(qurl, "", XUI_REFERER, "", &jar, 16384);
        std::string qrsig = jar.get("qrsig");
        std::vector<uint8_t> grid;
        int n = qr.status == 200 ? decode_qr_grid(qr.body, grid) : 0;
        if (qrsig.empty() || n <= 0) {
            ESP_LOGW(TAG, "fetch QR failed status=%d qrsig=%d n=%d, retrying", qr.status, !qrsig.empty(), n);
            set_stage(Stage::kFetchingQr);
            sleep_ms(2500, stop_flag);
            continue;
        }
        set_grid(grid, n);
        ESP_LOGI(TAG, "QR fetched OK (modules=%d), refresh timer reset to 180s", n);
        uint32_t born_ms = now_ms();
        uint32_t next_poll_ms = now_ms() + 1500;
        bool authenticating = false;
        QrPoller poller;

        while (!stop_flag.load()) {
            if (!authenticating && now_ms() - born_ms >= QR_TTL_MS) {
                ESP_LOGI(TAG, "QR reached 180s local TTL -> auto refresh");
                break;
            }
            if (now_ms() >= next_poll_ms) {
                next_poll_ms = now_ms() + 2000;
                ReqOut pr = poller.poll(build_ptqrlogin_url(qrsig), jar.header_for("xui.ptlogin2.qq.com"), &jar);
                PtuiCb cb = parse_ptuicb(pr.body);
                ESP_LOGI(TAG, "poll status=%d code=%s msg=%s", pr.status, cb.code.c_str(), cb.msg.c_str());
                if (cb.code == "65") {
                    ESP_LOGI(TAG, "server code=65 (QR expired) -> refresh QR");
                    break;
                } else if (cb.code == "67") {
                    // Verified on device: code=67 msg is QR-authenticating in progress, NOT expired!
                    authenticating = true;
                    set_stage(Stage::kVerifying);
                } else if (cb.code == "0") {
                    poller.close(); // release TLS connection before exchange chain
                    set_stage(Stage::kVerifying);
                    std::string ck = exchange_for_cookie(jar, cb.url, stop_flag);
                    if (stop_flag.load()) break;
                    if (!ck.empty()) {
                        set_stage(Stage::kVerifying);
                        if (!verify || verify(ck)) {
                            save_cookie(ck);
                            set_stage(Stage::kIdle);
                            return ck;
                        }
                        ESP_LOGW(TAG, "candidate cookie failed music API verify, showing new QR");
                    }
                    break; // fetch a fresh QR and continue
                } else if (cb.code == "66") {
                    bool confirm_hint = cb.msg.find("\xC8\xB7\xC8\xCF") != std::string::npos; // GBK confirm
                    set_stage(confirm_hint ? Stage::kConfirming : Stage::kWaiting);
                }
            }
            sleep_ms(200, stop_flag);
        }
        if (stop_flag.load()) break;
        set_stage(Stage::kFetchingQr);
        sleep_ms(300, stop_flag);
    }
    set_stage(Stage::kIdle);
    return "";
}

} // namespace qq_qr
