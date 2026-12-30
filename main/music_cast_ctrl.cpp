#include "music_cast_ctrl.hpp"
#include "music_cast_util.hpp"
#include "music_cast_parse.hpp"
#include "qq_qr_parse.hpp"
#include "qq_qr_login.hpp"
#include "power.hpp"

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "cJSON.h"

#ifndef QQ_FAV_TID
#define QQ_FAV_TID "1562244940"
#endif

namespace {
constexpr char TAG[] = "music_cast";
constexpr char SPEAKER_BASE[] = "http://192.168.101.233:49494";
constexpr char AV_PATH[] = "/upnp/control/rendertransport1";
constexpr char AV_SVC[] = "urn:schemas-upnp-org:service:AVTransport:1";
constexpr char QP_PATH[] = "/upnp/control/QPlay";
constexpr char QP_SVC[] = "urn:schemas-tencent-com:service:QPlay:2";
constexpr char RC_PATH[] = "/upnp/control/rendercontrol1";
constexpr char RC_SVC[] = "urn:schemas-upnp-org:service:RenderingControl:1";
constexpr int PAGE_SIZE = 16;
constexpr int REFILL_MAX_TRACKS = 200; // speaker queue capacity is 300

using music_cast::Track;

std::atomic<music_cast::State> state_{music_cast::State::kIdle};
std::atomic<bool> task_running_{false};
std::atomic<bool> stop_req_{false};
std::atomic<bool> stop_speaker_req_{false};
std::atomic<int> cmd_{0}; // 1=toggle pause, 2=next, 3=toggle play mode
std::atomic<int> track_{1}, track_count_{0}, pos_sec_{0}, dur_sec_{0}, error_code_{0};
std::atomic<bool> paused_{false};
std::atomic<bool> random_mode_{false};
std::atomic<int> source_{0}; // 0=收藏 1=刷歌 2=30首
std::atomic<bool> resyncing_{false};

// Load persisted play mode & source from NVS (written by qq_qr::save_pref_u8).
void load_saved_mode_and_source_once()
{
    static bool loaded = false;
    if (loaded) return;
    loaded = true;
    uint8_t m = 0, sv = 0;
    if (qq_qr::load_pref_u8("mode", &m)) random_mode_ = (m != 0);
    if (qq_qr::load_pref_u8("src", &sv) && sv < music_cast::kSrcCount) source_ = static_cast<int>(sv);
    ESP_LOGI(TAG, "loaded NVS prefs: random_mode=%d source=%d", (int)random_mode_.load(), source_.load());
}
std::atomic<int> volume_{-1};
std::atomic<int> vol_delta_{0};

std::mutex s_meta_mtx;
std::string s_now_title, s_now_artist;

void set_now_meta(const std::string &t, const std::string &a)
{
    std::lock_guard<std::mutex> lk(s_meta_mtx);
    s_now_title = t;
    s_now_artist = a;
}

void set_err(int code)
{
    error_code_ = code;
    state_ = music_cast::State::kError;
}

std::string get_body(const std::string &url, const char *referer, const std::string &cookie = std::string())
{
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = 10000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 4096;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    std::string out;
    if (!client) return out;
    esp_http_client_set_header(client, "User-Agent", "Mozilla/5.0");
    esp_http_client_set_header(client, "Referer", referer);
    if (!cookie.empty()) esp_http_client_set_header(client, "Cookie", cookie.c_str());

    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        if (esp_http_client_get_status_code(client) == 200) {
            out.reserve(38000);
            char chunk[2048];
            while (!stop_req_.load()) {
                int n = esp_http_client_read(client, chunk, sizeof(chunk));
                if (n <= 0) break;
                out.append(chunk, n);
                if (out.size() > 90 * 1024) break;
            }
        } else {
            ESP_LOGW(TAG, "http GET status=%d", esp_http_client_get_status_code(client));
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return out;
}

std::string xml_value(const std::string &xml, const char *tag)
{
    std::string open = std::string("<") + tag + ">";
    std::string close = std::string("</") + tag + ">";
    auto a = xml.find(open);
    if (a == std::string::npos) return "";
    a += open.size();
    auto b = xml.find(close, a);
    if (b == std::string::npos) return "";
    return xml.substr(a, b - a);
}

int soap_post(const char *path, const char *svc, const char *action, const std::string &inner, std::string *resp)
{
    std::string url = std::string(SPEAKER_BASE) + path;
    std::string body = std::string(
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
        "<s:Body><u:") + action + " xmlns:u=\"" + svc + "\">" + inner + "</u:" + action + "></s:Body></s:Envelope>";

    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_POST;
    cfg.timeout_ms = 8000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 4096;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return -1;
    esp_http_client_set_header(client, "Content-Type", "text/xml; charset=\"utf-8\"");
    std::string sa = std::string("\"") + svc + "#" + action + "\"";
    esp_http_client_set_header(client, "SOAPAction", sa.c_str());
    esp_http_client_set_header(client, "Connection", "close");

    int status = -1;
    if (esp_http_client_open(client, body.size()) == ESP_OK) {
        int off = 0, total = static_cast<int>(body.size());
        while (off < total) {
            int w = esp_http_client_write(client, body.data() + off, total - off);
            if (w <= 0) break;
            off += w;
        }
        esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        if (resp) {
            char chunk[1024];
            while (true) {
                int n = esp_http_client_read(client, chunk, sizeof(chunk));
                if (n <= 0) break;
                resp->append(chunk, n);
                if (resp->size() > 16384) break;
            }
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return status;
}

int av_post(const char *action, const std::string &inner)
{
    return soap_post(AV_PATH, AV_SVC, action, inner, nullptr);
}

int get_speaker_volume()
{
    std::string resp;
    if (soap_post(RC_PATH, RC_SVC, "GetVolume", "<InstanceID>0</InstanceID><Channel>Master</Channel>", &resp) != 200) return -1;
    std::string v = xml_value(resp, "CurrentVolume");
    return v.empty() ? -1 : std::atoi(v.c_str());
}

bool set_speaker_volume(int v)
{
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    return soap_post(RC_PATH, RC_SVC, "SetVolume",
        "<InstanceID>0</InstanceID><Channel>Master</Channel><DesiredVolume>" + std::to_string(v) + "</DesiredVolume>", nullptr) == 200;
}

int get_speaker_pos(bool *playing)
{
    std::string resp;
    if (soap_post(AV_PATH, AV_SVC, "GetPositionInfo", "<InstanceID>0</InstanceID>", &resp) != 200) return -1;
    if (playing) {
        *playing = false;
        std::string ti;
        if (soap_post(AV_PATH, AV_SVC, "GetTransportInfo", "<InstanceID>0</InstanceID>", &ti) == 200) {
            *playing = xml_value(ti, "CurrentTransportState") == "PLAYING";
        }
    }
    std::string rel = xml_value(resp, "RelTime");
    return rel.empty() ? -1 : music_cast::parse_hms(rel);
}

std::string s_spk_res, s_spk_title, s_spk_artist;

std::string sync_position_from_speaker(const std::vector<Track> &queue_meta)
{
    std::string tinfo;
    bool have_ti = (soap_post(AV_PATH, AV_SVC, "GetTransportInfo", "<InstanceID>0</InstanceID>", &tinfo) == 200);
    std::string tstate = have_ti ? xml_value(tinfo, "CurrentTransportState") : "";
    std::string resp;
    if (soap_post(AV_PATH, AV_SVC, "GetPositionInfo", "<InstanceID>0</InstanceID>", &resp) == 200) {
        int tr = std::atoi(xml_value(resp, "Track").c_str());
        int pos = music_cast::parse_hms(xml_value(resp, "RelTime"));
        int dur = music_cast::parse_hms(xml_value(resp, "TrackDuration"));
        int cnt = static_cast<int>(queue_meta.size());
        auto dm = qq_qr::parse_didl_meta(xml_value(resp, "TrackMetaData"));
        s_spk_res = dm.res; s_spk_title = dm.title; s_spk_artist = dm.artist;
        if (tstate != "TRANSITIONING" && tr >= 1) {
            track_ = tr;
            if (tr <= cnt && !queue_meta[tr - 1].title.empty()) {
                set_now_meta(queue_meta[tr - 1].title, queue_meta[tr - 1].artist);
            } else if (!dm.title.empty() || !dm.artist.empty()) {
                std::string ct, ca;
                { std::lock_guard<std::mutex> lk(s_meta_mtx); ct = s_now_title; ca = s_now_artist; }
                set_now_meta(dm.title.empty() ? ct : dm.title, dm.artist.empty() ? ca : dm.artist);
            }
        }
        if (pos >= 0) pos_sec_ = pos;
        if (dur > 0) dur_sec_ = dur;
    }
    if (have_ti) {
        bool p = tstate == "PAUSED_PLAYBACK";
        paused_ = p;
        if (state_.load() != music_cast::State::kError) {
            state_ = p ? music_cast::State::kPaused : music_cast::State::kPlaying;
        }
    }
    int v = get_speaker_volume();
    if (v >= 0) volume_ = v;
    return tstate;
}

// SOUND X UPnP only accepts NORMAL / REPEAT_ALL / INTRO (RANDOM/SHUFFLE return 401).
// Loop mode uses REPEAT_ALL; random order is driven locally by the board with NORMAL mode.
bool apply_play_mode(bool want_random)
{
    const char *mode = want_random ? "NORMAL" : "REPEAT_ALL";
    bool ok = (av_post("SetPlayMode", std::string("<InstanceID>0</InstanceID><NewPlayMode>") + mode + "</NewPlayMode>") == 200);
    ESP_LOGI(TAG, "apply play mode %s -> %s", mode, ok ? "OK" : "FAILED");
    return ok;
}

bool seek_and_play(int next_t, std::vector<Track> &queue_meta)
{
    if (next_t < 1 || next_t > track_count_.load()) return false;
    av_post("Seek", "<InstanceID>0</InstanceID><Unit>TRACK_NR</Unit><Target>" + std::to_string(next_t) + "</Target>");
    vTaskDelay(pdMS_TO_TICKS(200));
    av_post("Pause", "<InstanceID>0</InstanceID>");
    vTaskDelay(pdMS_TO_TICKS(200));
    if (av_post("Play", "<InstanceID>0</InstanceID><Speed>1</Speed>") == 200) {
        track_ = next_t; pos_sec_ = 0; paused_ = false; state_ = music_cast::State::kPlaying;
        if (next_t <= static_cast<int>(queue_meta.size())) {
            set_now_meta(queue_meta[next_t - 1].title, queue_meta[next_t - 1].artist);
        }
        return true;
    }
    return false;
}

int pick_random_track(int exclude)
{
    int cnt = track_count_.load();
    if (cnt <= 1) return 1;
    int r = static_cast<int>(esp_random() % static_cast<uint32_t>(cnt)) + 1;
    if (r == exclude) r = (r % cnt) + 1;
    return r;
}

// Fetch one page of favorites and return playable tracks; out_page_songs receives raw songs in page.
std::vector<Track> fetch_fav_page(int begin, int &out_page_songs, const std::string &cookie, int *out_total = nullptr)
{
    std::vector<Track> out;
    out_page_songs = 0;
    if (out_total) *out_total = 0;
    const std::string uin = music_cast::extract_uin(cookie.c_str());

    char data[512];
    std::snprintf(data, sizeof(data),
        "{\"comm\":{\"uin\":%s,\"format\":\"json\",\"ct\":24,\"cv\":0},"
        "\"req_0\":{\"module\":\"music.srfDissInfo.aiDissInfo\",\"method\":\"uniform_get_Dissinfo\","
        "\"param\":{\"disstid\":%s,\"song_begin\":%d,\"song_num\":%d,\"orderlist\":1,\"pic_dpi\":0,\"userinfo\":0}}}",
        uin.c_str(), QQ_FAV_TID, begin, PAGE_SIZE);
    std::string url = "http://u.y.qq.com/cgi-bin/musicu.fcg?format=json&loginUin=" + uin +
        "&hostUin=0&inCharset=utf8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&data=" +
        music_cast::url_encode(data);
    std::string referer = std::string("https://y.qq.com/n/ryqq/playlist/") + QQ_FAV_TID;
    std::string raw = get_body(url, referer.c_str(), cookie);
    if (raw.empty()) return out;

    cJSON *root = cJSON_Parse(raw.c_str());
    raw.clear(); raw.shrink_to_fit();
    if (!root) { ESP_LOGW(TAG, "fav json parse failed"); return out; }
    cJSON *req0 = cJSON_GetObjectItem(root, "req_0");
    cJSON *jdata = cJSON_GetObjectItem(req0, "data");
    if (out_total) {
        cJSON *di = cJSON_GetObjectItem(jdata, "dirinfo");
        const cJSON *sn = cJSON_GetObjectItem(di, "songnum");
        if (cJSON_IsNumber(sn) && sn->valueint > 0) *out_total = sn->valueint;
    }
    cJSON *songlist = cJSON_GetObjectItem(jdata, "songlist");
    int n = cJSON_IsArray(songlist) ? cJSON_GetArraySize(songlist) : 0;
    if (n > PAGE_SIZE) n = PAGE_SIZE;

    struct Meta { std::string mid, title, artist, album, songid; int dur; } meta[PAGE_SIZE];
    int meta_n = 0;
    for (int i = 0; i < n; ++i) {
        const cJSON *s = cJSON_GetArrayItem(songlist, i);
        const cJSON *mid = cJSON_GetObjectItem(s, "mid");
        if (!cJSON_IsString(mid) || !mid->valuestring) continue;
        Meta m;
        m.mid = mid->valuestring;
        m.dur = 180;
        const cJSON *nm = cJSON_GetObjectItem(s, "name");
        if (cJSON_IsString(nm)) m.title = nm->valuestring;
        cJSON *singers = cJSON_GetObjectItem(s, "singer");
        if (cJSON_IsArray(singers)) {
            for (int k = 0; k < cJSON_GetArraySize(singers); ++k) {
                const cJSON *sn = cJSON_GetObjectItem(cJSON_GetArrayItem(singers, k), "name");
                if (cJSON_IsString(sn) && sn->valuestring) {
                    if (!m.artist.empty()) m.artist += "/";
                    m.artist += sn->valuestring;
                }
            }
        }
        cJSON *alb = cJSON_GetObjectItem(s, "album");
        if (cJSON_IsObject(alb)) {
            const cJSON *an = cJSON_GetObjectItem(alb, "name");
            if (cJSON_IsString(an)) m.album = an->valuestring;
        }
        const cJSON *sid = cJSON_GetObjectItem(s, "id");
        m.songid = std::to_string(cJSON_IsNumber(sid) ? sid->valueint : 0);
        const cJSON *iv = cJSON_GetObjectItem(s, "interval");
        if (cJSON_IsNumber(iv) && iv->valueint > 0) m.dur = iv->valueint;
        meta[meta_n++] = m;
    }
    cJSON_Delete(root);
    out_page_songs = meta_n;
    if (meta_n == 0) return out;

    std::string mids_json, types_json;
    for (int i = 0; i < meta_n; ++i) {
        if (i) { mids_json += ","; types_json += ",0"; } else types_json = "0";
        mids_json += "\"" + meta[i].mid + "\"";
    }
    std::string vbody = std::string(
        "{\"req_0\":{\"module\":\"vkey.GetVkeyServer\",\"method\":\"CgiGetVkey\",\"param\":{"
        "\"guid\":\"2796982635\",\"songmid\":[") + mids_json + "],\"songtype\":[" + types_json +
        "],\"uin\":\"" + uin + "\",\"loginflag\":1,\"platform\":\"20\"}},"
        "\"comm\":{\"uin\":" + uin + ",\"format\":\"json\",\"ct\":24,\"cv\":0}}";
    std::string vurl = std::string("http://u.y.qq.com/cgi-bin/musicu.fcg?-=getplaysongvkey&g_tk=5381&loginUin=") +
        uin + "&hostUin=0&format=json&inCharset=utf8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&data=" +
        music_cast::url_encode(vbody);
    std::string vraw = get_body(vurl, "https://y.qq.com/", cookie);
    if (vraw.empty()) return out;

    cJSON *vroot = cJSON_Parse(vraw.c_str());
    vraw.clear(); vraw.shrink_to_fit();
    if (!vroot) return out;
    cJSON *vd = cJSON_GetObjectItem(cJSON_GetObjectItem(vroot, "req_0"), "data");
    cJSON *sip = cJSON_GetObjectItem(vd, "sip");
    cJSON *mi = cJSON_GetObjectItem(vd, "midurlinfo");

    std::string domain;
    if (cJSON_IsArray(sip)) {
        for (int i = 0; i < cJSON_GetArraySize(sip); ++i) {
            const cJSON *it = cJSON_GetArrayItem(sip, i);
            if (cJSON_IsString(it) && it->valuestring) {
                if (domain.empty()) domain = it->valuestring;
                if (strncmp(it->valuestring, "http://ws", 9) != 0) { domain = it->valuestring; break; }
            }
        }
    }
    if (!domain.empty() && cJSON_IsArray(mi)) {
        for (int i = 0; i < meta_n; ++i) {
            for (int k = 0; k < cJSON_GetArraySize(mi); ++k) {
                const cJSON *info = cJSON_GetArrayItem(mi, k);
                const cJSON *sm = cJSON_GetObjectItem(info, "songmid");
                const cJSON *pu = cJSON_GetObjectItem(info, "purl");
                if (cJSON_IsString(sm) && meta[i].mid == sm->valuestring &&
                    cJSON_IsString(pu) && pu->valuestring && pu->valuestring[0]) {
                    Track t{meta[i].title, meta[i].artist, meta[i].album, domain + pu->valuestring, meta[i].songid, meta[i].dur};
                    out.push_back(t);
                    break;
                }
            }
        }
    }
    cJSON_Delete(vroot);
    return out;
}

// Read large playlist JSON into external PSRAM so internal RAM and the 90KB std::string cap are not hit.
struct PsramText {
    char *p = nullptr;
    size_t len = 0;
    PsramText() = default;
    PsramText(const PsramText &) = delete;
    PsramText &operator=(const PsramText &) = delete;
    PsramText(PsramText &&o) : p(o.p), len(o.len) { o.p = nullptr; o.len = 0; }
    ~PsramText() { if (p) heap_caps_free(p); }
};

PsramText get_body_psram(const std::string &url, const char *referer, const std::string &cookie, size_t cap)
{
    PsramText out;
    esp_http_client_config_t cfg = {};
    cfg.url = url.c_str();
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = 10000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 4096;
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return out;
    esp_http_client_set_header(client, "User-Agent", "Mozilla/5.0");
    esp_http_client_set_header(client, "Referer", referer);
    if (!cookie.empty()) esp_http_client_set_header(client, "Cookie", cookie.c_str());

    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        if (esp_http_client_get_status_code(client) == 200) {
            out.p = static_cast<char *>(heap_caps_malloc(cap + 1, MALLOC_CAP_SPIRAM));
            if (!out.p) {
                ESP_LOGE(TAG, "PSRAM alloc %u failed", (unsigned)(cap + 1));
            } else {
                while (out.len < cap && !stop_req_.load()) {
                    size_t room = cap - out.len;
                    int want = room > 2048 ? 2048 : static_cast<int>(room);
                    int n = esp_http_client_read(client, out.p + out.len, want);
                    if (n <= 0) break;
                    out.len += static_cast<size_t>(n);
                }
                out.p[out.len] = '\0';
                if (out.len >= cap) ESP_LOGW(TAG, "psram body hit cap %u", (unsigned)cap);
            }
        } else {
            ESP_LOGW(TAG, "http GET(psram) status=%d", esp_http_client_get_status_code(client));
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    return out;
}

// Resolve vkey URLs for metas[begin..end) in sub-batches of PAGE_SIZE (small JSON DOM per batch).
void fetch_vkey_for_metas(const std::vector<music_cast::SongMeta> &metas, size_t begin, size_t end,
                          const std::string &cookie, std::vector<Track> &out)
{
    const std::string uin = music_cast::extract_uin(cookie.c_str());
    for (size_t b = begin; b < end && !stop_req_.load(); b += PAGE_SIZE) {
        size_t e = (b + PAGE_SIZE < end) ? (b + PAGE_SIZE) : end;
        std::string mids_json, types_json;
        std::vector<music_cast::SongMeta> sub;
        sub.reserve(e - b);
        for (size_t i = b; i < e; ++i) {
            if (i > b) { mids_json += ","; types_json += ","; }
            mids_json += "\"" + metas[i].mid + "\"";
            types_json += std::to_string(metas[i].type >= 0 ? metas[i].type : 0);
            sub.push_back(metas[i]);
        }
        std::string vbody = std::string(
            "{\"req_0\":{\"module\":\"vkey.GetVkeyServer\",\"method\":\"CgiGetVkey\",\"param\":{"
            "\"guid\":\"2796982635\",\"songmid\":[") + mids_json + "],\"songtype\":[" + types_json +
            "],\"uin\":\"" + uin + "\",\"loginflag\":1,\"platform\":\"20\"}},"
            "\"comm\":{\"uin\":" + uin + ",\"format\":\"json\",\"ct\":24,\"cv\":0}}";
        std::string vurl = std::string("http://u.y.qq.com/cgi-bin/musicu.fcg?-=getplaysongvkey&g_tk=5381&loginUin=") +
            uin + "&hostUin=0&format=json&inCharset=utf8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&data=" +
            music_cast::url_encode(vbody);
        std::string vraw = get_body(vurl, "https://y.qq.com/", cookie);
        if (!vraw.empty()) music_cast::parse_vkey_tracks(vraw.data(), vraw.size(), sub, out);
        vraw.clear(); vraw.shrink_to_fit();
    }
}

// 每日30首: dirid 202 returns all 30 songs (~143KB raw); parse per-song in PSRAM then 2 vkey batches.
void fetch_daily_tracks(const std::string &cookie, std::vector<Track> &out)
{
    std::vector<music_cast::SongMeta> metas;
    {
        std::string url = music_cast::build_source_list_url(music_cast::kSrcDaily, 1, music_cast::extract_uin(cookie.c_str()));
        PsramText raw = get_body_psram(url, "https://y.qq.com/n/ryqq/playlist/202", cookie, 200 * 1024);
        if (!raw.p || raw.len == 0) return;
        music_cast::for_each_json_object(raw.p, raw.len, "songlist", [&](const char *p, size_t n) {
            if (metas.size() >= 30) return;
            music_cast::SongMeta m;
            if (music_cast::parse_song_meta_json(p, n, false, m)) metas.push_back(std::move(m));
        });
    }
    ESP_LOGI(TAG, "daily30 metas=%u", (unsigned)metas.size());
    fetch_vkey_for_metas(metas, 0, metas.size(), cookie, out);
}

// 刷歌模式: GetRadarSong pages (~5 songs each). Pull up to 2 pages per batch, dedup by mid, 1 vkey batch.
void fetch_radar_tracks(const std::string &cookie, int &radar_page, std::vector<std::string> &seen, std::vector<Track> &out)
{
    std::vector<music_cast::SongMeta> batch_metas;
    std::string uin = music_cast::extract_uin(cookie.c_str());
    for (int pages = 0; pages < 2 && batch_metas.size() < 16 && !stop_req_.load(); ++pages) {
        int page = radar_page < 1 ? 1 : radar_page;
        radar_page = (page >= 100) ? 1 : (page + 1);
        std::vector<music_cast::SongMeta> page_metas;
        {
            std::string url = music_cast::build_source_list_url(music_cast::kSrcRadar, page, uin);
            PsramText raw = get_body_psram(url, "https://y.qq.com/", cookie, 128 * 1024);
            if (!raw.p || raw.len == 0) continue;
            int objs = music_cast::for_each_json_object(raw.p, raw.len, "VecSongs", [&](const char *p, size_t n) {
                music_cast::SongMeta m;
                if (music_cast::parse_song_meta_json(p, n, true, m)) page_metas.push_back(std::move(m));
            });
            if (objs == 0) { radar_page = 1; continue; }
        }
        for (auto &m : page_metas) {
            if (batch_metas.size() >= 16) break;
            bool dup = false;
            for (const auto &s : seen) if (s == m.mid) { dup = true; break; }
            for (const auto &b : batch_metas) if (b.mid == m.mid) { dup = true; break; }
            if (dup) continue;
            seen.push_back(m.mid);
            batch_metas.push_back(std::move(m));
        }
    }
    while (seen.size() > 400) seen.erase(seen.begin(), seen.begin() + 100);
    ESP_LOGI(TAG, "radar batch metas=%u next_page=%d seen=%u", (unsigned)batch_metas.size(), radar_page, (unsigned)seen.size());
    fetch_vkey_for_metas(batch_metas, 0, batch_metas.size(), cookie, out);
}

bool s_qown_known = false;
std::string s_qown_val;
std::string s_last_cur_sig;

void mark_our_playing(bool owned)
{
    std::string v = owned ? "1" : "0";
    if (s_qown_known && s_qown_val == v) return;
    if (qq_qr::save_str("qown", v)) { s_qown_known = true; s_qown_val = v; }
}

void update_cur_trk_record(const std::vector<Track> &qm)
{
    std::string sig;
    int t = track_.load();
    if (t >= 1 && t <= static_cast<int>(qm.size()) && !qm[t - 1].title.empty()) {
        sig = qq_qr::make_track_sig(qm[t - 1].url, qm[t - 1].title, qm[t - 1].artist);
    } else if (!s_spk_title.empty() || !s_spk_res.empty()) {
        sig = qq_qr::make_track_sig(s_spk_res, s_spk_title, s_spk_artist);
    }
    if (!sig.empty() && sig != s_last_cur_sig) {
        if (qq_qr::save_str("cur_trk", sig)) s_last_cur_sig = sig;
    }
}

int get_speaker_track_count()
{
    std::string resp;
    if (soap_post(QP_PATH, QP_SVC, "GetTracksCount", "", &resp) != 200) return 0;
    return std::atoi(xml_value(resp, "NrTracks").c_str());
}

// Only after an unclean exit/reboot (marker still "1" and speaker still playing our pushed track):
// attach read-only without SetTracksInfo / Seek / Play so speaker audio is never interrupted.
bool try_adopt_speaker_session(std::string &out_cookie)
{
    if (qq_qr::load_str("qown") != "1") {
        s_qown_known = true; s_qown_val = "0";
        return false;
    }
    s_qown_known = true; s_qown_val = "1";
    std::string saved_sig = qq_qr::load_str("cur_trk");
    if (saved_sig.empty()) return false;

    std::string ti;
    if (soap_post(AV_PATH, AV_SVC, "GetTransportInfo", "<InstanceID>0</InstanceID>", &ti) != 200) return false;
    std::string tstate = xml_value(ti, "CurrentTransportState");
    if (tstate != "PLAYING" && tstate != "PAUSED_PLAYBACK") return false;

    std::string mi;
    if (soap_post(AV_PATH, AV_SVC, "GetMediaInfo", "<InstanceID>0</InstanceID>", &mi) != 200) return false;
    std::string cur_uri = qq_qr::lower_copy(qq_qr::xml_unescape(xml_value(mi, "CurrentURI")));
    if (cur_uri.find("qplay") == std::string::npos) {
        ESP_LOGI(TAG, "adopt skip: CurrentURI not qplay (%s)", cur_uri.c_str());
        return false;
    }

    std::string pr;
    if (soap_post(AV_PATH, AV_SVC, "GetPositionInfo", "<InstanceID>0</InstanceID>", &pr) != 200) return false;
    int tr = std::atoi(xml_value(pr, "Track").c_str());
    int pos = music_cast::parse_hms(xml_value(pr, "RelTime"));
    int dur = music_cast::parse_hms(xml_value(pr, "TrackDuration"));
    std::string turi = qq_qr::xml_unescape(xml_value(pr, "TrackURI"));
    auto dm = qq_qr::parse_didl_meta(xml_value(pr, "TrackMetaData"));
    if (tr < 1) return false;
    bool match = qq_qr::track_sig_matches(saved_sig, turi, dm.res, dm.title);
    ESP_LOGI(TAG, "adopt probe match=%d tr=%d pos=%d title=%s", match ? 1 : 0, tr, pos, dm.title.c_str());
    if (!match || stop_req_.load()) return false;

    int nr = get_speaker_track_count();
    track_count_ = nr > tr ? nr : tr;
    track_ = tr;
    pos_sec_ = pos >= 0 ? pos : 0;
    dur_sec_ = dur > 0 ? dur : 180;
    paused_ = (tstate == "PAUSED_PLAYBACK");
    state_ = paused_ ? music_cast::State::kPaused : music_cast::State::kPlaying;
    error_code_ = 0;
    s_spk_res = dm.res; s_spk_title = dm.title; s_spk_artist = dm.artist;
    std::string f1, ft, fa;
    if (qq_qr::split_track_sig(saved_sig, f1, ft, fa)) {
        set_now_meta(dm.title.empty() ? ft : dm.title, dm.artist.empty() ? fa : dm.artist);
    } else {
        set_now_meta(dm.title, dm.artist);
    }
    s_last_cur_sig = saved_sig;
    out_cookie = qq_qr::load_saved_cookie();
    volume_ = get_speaker_volume();
    ESP_LOGI(TAG, "adopted speaker playback (track=%d/%d pos=%ds), no push/seek", tr, track_count_.load(), pos_sec_.load());
    return true;
}

std::string build_tracks_meta_xml(const std::vector<Track> &tracks)
{
    std::string tj;
    tj.reserve(tracks.size() * 520 + 64);
    tj = "{\"TracksMetaData\":[";
    for (size_t i = 0; i < tracks.size(); ++i) {
        const auto &t = tracks[i];
        if (i) tj += ",";
        tj += "{\"trackURIs\":[\"" + music_cast::json_escape(t.url) + "\"],\"title\":\"" +
            music_cast::json_escape(t.title) + "\",\"creator\":\"" + music_cast::json_escape(t.artist) +
            "\",\"album\":\"" + music_cast::json_escape(t.album) + "\",\"albumArtURI\":\"\",\"songID\":\"" +
            t.songid + "\",\"duration\":\"" + music_cast::format_hms(t.dur_sec) +
            "\",\"protocolInfo\":\"http-get:*:audio/aac:DLNA.ORG_PN=AAC;DLNA.ORG_OP=01;\",\"lyric\":\"\",\"tag\":\"\"}";
    }
    tj += "]}";
    return music_cast::xml_escape(tj);
}

bool push_queue(const std::vector<Track> &tracks)
{
    std::string tj_xml = build_tracks_meta_xml(tracks);
    av_post("SetAVTransportURI", "<InstanceID>0</InstanceID><CurrentURI>qplay://1</CurrentURI><CurrentURIMetaData></CurrentURIMetaData>");
    if (stop_req_.load()) return false;
    int st = soap_post(QP_PATH, QP_SVC, "SetTracksInfo",
        "<QueueID>1</QueueID><StartingIndex>-1</StartingIndex><NextIndex>1</NextIndex><TracksMetaData>" + tj_xml + "</TracksMetaData>", nullptr);
    if (st != 200) return false;
    av_post("SetPlayMode", std::string("<InstanceID>0</InstanceID><NewPlayMode>") + (random_mode_.load() ? "NORMAL" : "REPEAT_ALL") + "</NewPlayMode>");
    bool ok = av_post("Play", "<InstanceID>0</InstanceID><Speed>1</Speed>") == 200;
    if (ok) mark_our_playing(true);
    return ok;
}

// Append tracks to end of speaker's existing QPlay queue without interrupting current playback.
int append_tracks_to_speaker(const std::vector<Track> &more)
{
    if (more.empty()) return 0;
    std::string tc_resp;
    int nr = 0;
    if (soap_post(QP_PATH, QP_SVC, "GetTracksCount", "", &tc_resp) == 200) {
        nr = std::atoi(xml_value(tc_resp, "NrTracks").c_str());
    }
    int start_idx = nr + 1;
    std::string tj_xml = build_tracks_meta_xml(more);
    std::string inner = "<QueueID>1</QueueID><StartingIndex>" + std::to_string(start_idx) +
        "</StartingIndex><TracksMetaData>" + tj_xml + "</TracksMetaData>";
    std::string resp;
    if (soap_post(QP_PATH, QP_SVC, "InsertTracks", inner, &resp) != 200) {
        ESP_LOGW(TAG, "InsertTracks failed");
        return 0;
    }
    int ns = std::atoi(xml_value(resp, "NumberOfSuccess").c_str());
    ESP_LOGI(TAG, "background refill: InsertTracks at %d -> NumberOfSuccess=%d (got %d tracks)",
             start_idx, ns, (int)more.size());
    return ns > 0 ? ns : 0;
}

bool verify_qr_cookie(const std::string &ck)
{
    int ps = 0;
    return !fetch_fav_page(0, ps, ck).empty();
}

void worker_task(void *)
{
    track_ = 1; track_count_ = 0; pos_sec_ = 0; dur_sec_ = 0; error_code_ = 0; paused_ = false;
    resyncing_ = false;
    volume_ = -1; vol_delta_ = 0; // random_mode_ intentionally kept across app sessions
    state_ = music_cast::State::kConnecting;
    std::vector<Track> queue_meta;

    auto finish_exit = [&]() {
        if (stop_speaker_req_.exchange(false)) {
            mark_our_playing(false);
            if (wifi_connected()) {
                av_post("Pause", "<InstanceID>0</InstanceID>");
                av_post("Stop", "<InstanceID>0</InstanceID>");
                ESP_LOGI(TAG, "exit: sent Pause+Stop to speaker");
            }
        }
        queue_meta.clear(); queue_meta.shrink_to_fit();
        resyncing_ = false;
        state_ = music_cast::State::kIdle;
        task_running_ = false;
        vTaskDelete(nullptr);
    };

    for (int waited = 0; waited < 150 && !wifi_connected() && !stop_req_.load(); ++waited) {
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    if (stop_req_.load()) { finish_exit(); return; }
    if (!wifi_connected()) { set_err(1); finish_exit(); return; }

    int active_source = source_.load();
    int radar_page = 1;
    std::vector<std::string> radar_seen;
    int fav_offset = 0;
    std::string cookie;

    // Adopt our still-running speaker queue after unclean exit/reboot (before cookie/QR logic).
    bool adopted = try_adopt_speaker_session(cookie);
    if (adopted) {
        int nq = track_count_.load();
        queue_meta.assign(nq > 0 && nq <= 400 ? nq : 16, Track{});
    } else {
        state_ = music_cast::State::kLoading;

        int first_page_songs = 0, total_songs = 0, init_begin = 0;
        std::vector<Track> tracks;

        auto try_cookie = [&](const std::string &cand) -> bool {
            if (cand.empty() || stop_req_.load()) return false;
            std::vector<Track> cand_tracks;
            int cand_fp = 0, cand_total = 0, cand_begin = 0;
            int rpage = radar_page;
            std::vector<std::string> rseen = radar_seen;
            if (active_source == music_cast::kSrcFav) {
                cand_tracks = fetch_fav_page(0, cand_fp, cand, &cand_total);
                if (random_mode_.load() && cand_total > PAGE_SIZE && !stop_req_.load()) {
                    int off = static_cast<int>(esp_random() % static_cast<uint32_t>(cand_total));
                    int ps = 0;
                    std::vector<Track> rnd = fetch_fav_page(off, ps, cand);
                    if (!rnd.empty()) { cand_tracks = rnd; cand_begin = off; cand_fp = ps; }
                }
            } else if (active_source == music_cast::kSrcDaily) {
                fetch_daily_tracks(cand, cand_tracks);
            } else {
                fetch_radar_tracks(cand, rpage, rseen, cand_tracks);
            }
            if (cand_tracks.empty()) return false;
            tracks = std::move(cand_tracks);
            first_page_songs = cand_fp;
            total_songs = cand_total;
            init_begin = cand_begin;
            fav_offset = (first_page_songs < PAGE_SIZE) ? 0 : (init_begin + PAGE_SIZE);
            radar_page = rpage;
            radar_seen = rseen;
            cookie = cand;
            return true;
        };

        // Only local NVS cookie from board QR login is trusted (no cloud pull, no built-in fallback).
        bool ok_cookie = false;
        std::string saved_ck = qq_qr::load_saved_cookie();
        if (!saved_ck.empty()) {
            ESP_LOGI(TAG, "trying saved NVS cookie (%u bytes)", (unsigned)saved_ck.size());
            ok_cookie = try_cookie(saved_ck);
            if (!ok_cookie && !stop_req_.load()) {
                ESP_LOGW(TAG, "saved NVS cookie first fetch failed, retrying once before QR");
                vTaskDelay(pdMS_TO_TICKS(800));
                ok_cookie = try_cookie(saved_ck);
            }
        } else {
            ESP_LOGI(TAG, "no saved NVS cookie, entering QR login directly");
        }

        // All cookies expired/unavailable -> show QQ login QR on screen and wait for phone QQ scan.
        while (!ok_cookie && !stop_req_.load()) {
            state_ = music_cast::State::kQrLogin;
            error_code_ = 0;
            std::string scanned_ck = qq_qr::run_login(stop_req_, verify_qr_cookie);
            if (scanned_ck.empty()) break;
            if (try_cookie(scanned_ck)) {
                ok_cookie = true;
                break;
            }
            ESP_LOGW(TAG, "verified cookie failed source load, restarting QR login");
        }
        if (stop_req_.load()) { finish_exit(); return; }
        if (!ok_cookie || tracks.empty()) { set_err(2); finish_exit(); return; }

        state_ = music_cast::State::kPushing;
        track_count_ = static_cast<int>(tracks.size());
        track_ = 1; dur_sec_ = tracks[0].dur_sec; pos_sec_ = 0;
        set_now_meta(tracks[0].title, tracks[0].artist);
        bool confirmed = false;
        for (int attempt = 0; attempt < 3 && !stop_req_.load() && !confirmed; ++attempt) {
            if (!push_queue(tracks)) continue;
            for (int t = 0; t < 10 && !stop_req_.load(); ++t) {
                vTaskDelay(pdMS_TO_TICKS(500));
                bool playing_now = false;
                int pos = get_speaker_pos(&playing_now);
                if (pos > 0 && playing_now) { confirmed = true; pos_sec_ = pos; break; }
            }
        }

        if (!confirmed) {
            if (!stop_req_.load()) { set_err(3); state_ = music_cast::State::kError; task_running_ = false; vTaskDelete(nullptr); return; }
            finish_exit();
            return;
        }

        queue_meta = tracks;
        tracks.clear(); tracks.shrink_to_fit();
        paused_ = false;
        state_ = music_cast::State::kPlaying;
        volume_ = get_speaker_volume();
        update_cur_trk_record(queue_meta);
    }

    int64_t refill_next_ms = esp_timer_get_time() / 1000 + 12000;
    auto now_ms = []() { return esp_timer_get_time() / 1000; };
    ESP_LOGI(TAG, "%s; main loop ready (queue_meta=%d track_count=%d)",
             adopted ? "adopted speaker session" : "initial playback confirmed", (int)queue_meta.size(), track_count_.load());


    int tick = 0;
    bool wifi_lost = false;
    int64_t reconnect_settle_until_ms = 0;
    while (!stop_req_.load()) {
        vTaskDelay(pdMS_TO_TICKS(200));
        if (stop_req_.load()) break;
        if (!wifi_connected()) {
            if (!wifi_lost) resyncing_ = true; // entering WiFi-lost recovery (screen wake after standby)
            wifi_lost = true;
            tick = 0;
            continue;
        }
        if (wifi_lost) {
            // After screen-off standby (WiFi stopped), align local state to speaker without any Seek/Play/push.
            // Keep resyncing=true (UI shows spinner) until WiFi is back AND speaker UPnP responds.
            resyncing_ = true;
            if (reconnect_settle_until_ms == 0) {
                reconnect_settle_until_ms = now_ms() + 2000;
                cmd_ = 0; // drop stale commands accumulated while WiFi was off
                vol_delta_ = 0;
            }
            if (now_ms() >= reconnect_settle_until_ms) {
                std::string tstate = (state_.load() != music_cast::State::kError) ? sync_position_from_speaker(queue_meta) : std::string("PLAYING");
                if (!tstate.empty()) {
                    wifi_lost = false;
                    resyncing_ = false;
                    reconnect_settle_until_ms = 0;
                    tick = 0;
                    refill_next_ms = now_ms() + 10000;
                    ESP_LOGI(TAG, "WiFi reconnected: baseline resynced track=%d pos=%ds (no seek/push)", track_.load(), pos_sec_.load());
                } else {
                    reconnect_settle_until_ms = now_ms() + 2000; // speaker not reachable yet -> retry in 2s
                    ESP_LOGW(TAG, "WiFi back but speaker not responding yet, retrying resync...");
                }
            }
            continue;
        }

        int want_src = source_.load();
        if (want_src != active_source) {
            active_source = want_src;
            ESP_LOGI(TAG, "switch source -> %d (%s)", active_source, music_cast::source_label(active_source));
            state_ = music_cast::State::kLoading;
            error_code_ = 0;
            std::vector<Track> next;
            auto fetch_src = [&]() {
                next.clear();
                if (active_source == music_cast::kSrcFav) {
                    int fp = 0, total_n = 0, off_b = 0;
                    next = fetch_fav_page(0, fp, cookie, &total_n);
                    if (random_mode_.load() && total_n > PAGE_SIZE && !stop_req_.load()) {
                        int off = static_cast<int>(esp_random() % static_cast<uint32_t>(total_n));
                        int ps = 0;
                        std::vector<Track> rnd = fetch_fav_page(off, ps, cookie);
                        if (!rnd.empty()) { next = rnd; off_b = off; fp = ps; }
                    }
                    fav_offset = (fp < PAGE_SIZE) ? 0 : (off_b + PAGE_SIZE);
                } else {
                    fav_offset = 0;
                    if (active_source == music_cast::kSrcDaily) fetch_daily_tracks(cookie, next);
                    else fetch_radar_tracks(cookie, radar_page, radar_seen, next);
                }
            };
            fetch_src();
            // Cookie expired/invalid while running -> pop QR on screen, verify new cookie and retry.
            while (next.empty() && !stop_req_.load() && source_.load() == active_source) {
                state_ = music_cast::State::kQrLogin;
                error_code_ = 0;
                std::string ck = qq_qr::run_login(stop_req_, verify_qr_cookie);
                if (ck.empty()) break;
                cookie = ck;
                fetch_src();
            }
            if (stop_req_.load()) { next.clear(); break; }
            if (source_.load() != active_source) {
                state_ = paused_.load() ? music_cast::State::kPaused : music_cast::State::kPlaying;
                continue;
            }
            if (next.empty()) {
                set_err(2);
                tick = 0;
                refill_next_ms = now_ms() + 30000;
                continue;
            }
            state_ = music_cast::State::kPushing;
            track_count_ = static_cast<int>(next.size());
            track_ = 1; dur_sec_ = next[0].dur_sec; pos_sec_ = 0;
            set_now_meta(next[0].title, next[0].artist);
            bool pushed = push_queue(next);
            if (!pushed && !stop_req_.load()) pushed = push_queue(next);
            if (!pushed && !stop_req_.load()) {
                set_err(3);
                tick = 0;
                refill_next_ms = now_ms() + 30000;
                continue;
            }
            if (stop_req_.load()) { next.clear(); break; }
            queue_meta = next;
            next.clear(); next.shrink_to_fit();
            paused_ = false;
            state_ = music_cast::State::kPlaying;
            cmd_ = 0; vol_delta_ = 0;
            tick = 0;
            refill_next_ms = now_ms() + 12000;
            ESP_LOGI(TAG, "source %d pushed immediately with %d tracks", active_source, (int)queue_meta.size());
            continue;
        }

        int cmd = cmd_.exchange(0);
        if (cmd == 1 && track_count_.load() > 0) {
            if (paused_.load()) {
                if (av_post("Play", "<InstanceID>0</InstanceID><Speed>1</Speed>") == 200) {
                    paused_ = false; state_ = music_cast::State::kPlaying;
                }
            } else {
                if (av_post("Pause", "<InstanceID>0</InstanceID>") == 200) {
                    paused_ = true; state_ = music_cast::State::kPaused;
                }
            }
            tick = 0;
        } else if (cmd == 2 && track_count_.load() > 0) {
            int next_t = random_mode_.load() ? pick_random_track(track_.load()) : (track_.load() % track_count_.load()) + 1;
            seek_and_play(next_t, queue_meta);
            tick = 0;
        } else if (cmd == 3) {
            apply_play_mode(random_mode_.load());
            tick = 0;
        }

        int dv = vol_delta_.exchange(0);
        if (dv != 0 && state_.load() != music_cast::State::kError) {
            int cur = volume_.load();
            if (cur < 0) cur = get_speaker_volume();
            if (cur < 0) cur = 30;
            int nv = cur + dv;
            if (nv < 0) nv = 0;
            if (nv > 100) nv = 100;
            if (set_speaker_volume(nv)) volume_ = nv;
        }

        if (++tick >= 5) {
            tick = 0;
            if (state_.load() != music_cast::State::kError) {
                int prev_track = track_.load();
                bool want_play = !paused_.load() && state_.load() == music_cast::State::kPlaying;
                std::string tstate = sync_position_from_speaker(queue_meta);
                update_cur_trk_record(queue_meta);
                if (random_mode_.load() && want_play && state_.load() == music_cast::State::kPlaying &&
                    (tstate == "STOPPED" || (tstate == "PLAYING" && prev_track >= 1 && track_.load() != prev_track))) {
                    int r = pick_random_track(prev_track);
                    ESP_LOGI(TAG, "random mode auto-jump: prev=%d -> %d (tstate=%s)", prev_track, r, tstate.c_str());
                    seek_and_play(r, queue_meta);
                }
            }
        }

        if (now_ms() >= refill_next_ms && cmd_.load() == 0 && source_.load() == active_source &&
            state_.load() == music_cast::State::kPlaying && active_source != music_cast::kSrcDaily &&
            static_cast<int>(queue_meta.size()) < REFILL_MAX_TRACKS) {
            refill_next_ms = now_ms() + 12000;
            std::vector<Track> more;
            if (active_source == music_cast::kSrcRadar) {
                fetch_radar_tracks(cookie, radar_page, radar_seen, more);
            } else {
                int page_songs = 0;
                more = fetch_fav_page(fav_offset, page_songs, cookie);
                if (page_songs == 0) fav_offset = 0;
                else {
                    fav_offset += PAGE_SIZE;
                    if (page_songs < PAGE_SIZE) fav_offset = 0;
                }
            }
            if (!more.empty() && !stop_req_.load() && state_.load() == music_cast::State::kPlaying) {
                int room = REFILL_MAX_TRACKS - static_cast<int>(queue_meta.size());
                if (static_cast<int>(more.size()) > room) more.resize(room);
                int inserted = append_tracks_to_speaker(more);
                if (inserted > 0) {
                    for (int i = 0; i < inserted && i < static_cast<int>(more.size()); ++i) queue_meta.push_back(more[i]);
                    track_count_ = static_cast<int>(queue_meta.size());
                    ESP_LOGI(TAG, "refill appended %d tracks, local queue total=%d", inserted, (int)queue_meta.size());
                } else {
                    refill_next_ms = now_ms() + 30000;
                }
            }
            more.clear(); more.shrink_to_fit();
        }
    }
    finish_exit();
}

} // namespace

namespace music_cast {

Snapshot snapshot()
{
    auto qu = qq_qr::ui_state();
    return {state_.load(), track_.load(), track_count_.load(), pos_sec_.load(), dur_sec_.load(), error_code_.load(), volume_.load(), random_mode_.load(), source_.load(), qu.qr_n, qu.qr_seq, static_cast<int>(qu.stage), resyncing_.load()};
}

bool copy_qr_grid(uint8_t *dst, size_t dst_cap)
{
    return qq_qr::copy_grid(dst, dst_cap);
}

void get_now_meta(char *title, size_t tcap, char *artist, size_t acap)
{
    std::lock_guard<std::mutex> lk(s_meta_mtx);
    if (title && tcap) std::snprintf(title, tcap, "%s", s_now_title.c_str());
    if (artist && acap) std::snprintf(artist, acap, "%s", s_now_artist.c_str());
}

void start()
{
    load_saved_mode_and_source_once();
    if (task_running_.load()) return;
    resyncing_ = false;
    stop_req_ = false;
    stop_speaker_req_ = false;
    cmd_ = 0;
    task_running_ = true;
    if (xTaskCreate(worker_task, "music_cast", 12288, nullptr, 4, nullptr) != pdPASS) {
        task_running_ = false;
        set_err(4);
    }
}

void stop() { stop_req_ = true; }
void stop_playback() { stop_speaker_req_ = true; stop_req_ = true; }
void toggle_pause() { if (resyncing_.load()) return; cmd_ = 1; }
void next_track() { if (resyncing_.load()) return; cmd_ = 2; }
void change_volume(int delta) { if (resyncing_.load()) return; vol_delta_.fetch_add(delta); }
void toggle_play_mode() {
    if (resyncing_.load()) return;
    bool r = !random_mode_.load();
    random_mode_ = r; qq_qr::save_pref_u8("mode", r ? 1 : 0); cmd_ = 3;
}

int cycle_source()
{
    if (resyncing_.load()) return source_.load();
    int next_s = music_cast::next_source(source_.load());
    source_.store(next_s);
    qq_qr::save_pref_u8("src", static_cast<uint8_t>(next_s));
    if (!task_running_.load()) start();
    return next_s;
}

} // namespace music_cast
