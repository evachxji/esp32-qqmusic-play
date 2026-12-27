#include "music_mode.h"
#include "ui_shared.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

#include "esp_log.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_http_client.h"
#include "cJSON.h"

#include "qq_music_cookie.h"

#define TAG "qq_music"

#define SPEAKER_HTTP_BASE "http://192.168.101.233:49494"
#define AV_CTRL_PATH "/upnp/control/rendertransport1"
#define AV_SERVICE "urn:schemas-upnp-org:service:AVTransport:1"
#define QP_CTRL_PATH "/upnp/control/QPlay"
#define QP_SERVICE "urn:schemas-tencent-com:service:QPlay:2"

#ifndef QQ_FAV_TID
#define QQ_FAV_TID "1562244940"
#endif

#define QUEUE_MAX_TRACKS 16
#define FETCH_PAGE_SIZE 16
#define FETCH_JSON_CAP (48 * 1024)
#define SOAP_RESP_CAP 4096

typedef struct {
    char title[96];
    char artist[96];
    char album[96];
    char url[384];
    char songid[16];
    int duration_sec;
} track_item_t;

typedef struct {
    char mid[24];
    char title[96];
    char artist[96];
    char album[96];
    char songid[16];
    int interval;
} raw_song_t;

enum { UI_ST_INIT = 0, UI_ST_WIFI, UI_ST_FETCH, UI_ST_PUSH, UI_ST_PLAY, UI_ST_ERR };
enum { CMD_NONE = 0, CMD_TOGGLE = 1, CMD_NEXT = 2 };

static volatile bool s_task_running = false;
static volatile bool s_stop = false;
static volatile int s_cmd = CMD_NONE;
static volatile int s_ui_state = UI_ST_INIT;
static volatile bool s_paused = false;
static volatile int s_track_count = 0;
static volatile int s_cur_track = 1;
static volatile int s_queue_gen = 0; /* increments on each queue replacement */

static char s_status_text[96] = "";
static char s_title_text[128] = "";
static char s_artist_text[128] = "";

static track_item_t *s_items = NULL; /* live only while worker task is alive */
static char *s_fetch_buf = NULL;
static char s_soap_resp[SOAP_RESP_CAP];

static EventGroupHandle_t s_wifi_eg = NULL;
static bool s_wifi_inited = false;
static volatile bool s_wifi_has_ip = false;
#define WIFI_IP_BIT BIT0

static void set_status(int st, const char *txt)
{
    s_ui_state = st;
    if (txt) strlcpy(s_status_text, txt, sizeof(s_status_text));
}

/* ---------------- WiFi (read-only NVS credentials, RAM-only STA config) ---------------- */

static void wifi_event_handler(void *arg, esp_event_base_t event_base, int32_t event_id, void *event_data)
{
    (void)arg; (void)event_data;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_wifi_has_ip = false;
        if (!s_stop) esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        s_wifi_has_ip = true;
        if (s_wifi_eg) xEventGroupSetBits(s_wifi_eg, WIFI_IP_BIT);
    }
}

static bool read_sta_credentials(char *ssid, size_t ssid_cap, char *pswd, size_t pswd_cap)
{
    esp_err_t err = nvs_flash_init(); /* healthy existing NVS is opened without erase */
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: 0x%x", err);
        return false;
    }
    nvs_handle_t h;
    err = nvs_open("nvs.net80211", NVS_READONLY, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed: 0x%x", err);
        return false;
    }
    uint8_t buf[128] = {0};
    size_t slen = sizeof(buf), plen = sizeof(buf);
    if (nvs_get_blob(h, "sta.ssid", buf, &slen) == ESP_OK && slen > 0) {
        const char *s = (const char *)buf;
        if (slen >= 5 && buf[1] == 0 && buf[2] == 0 && buf[3] == 0 && buf[0] > 0 && buf[0] <= 32) {
            s = (const char *)(buf + 4);
        }
        strlcpy(ssid, s, ssid_cap);
    }
    memset(buf, 0, sizeof(buf));
    if (nvs_get_blob(h, "sta.pswd", buf, &plen) == ESP_OK && plen > 0) {
        strlcpy(pswd, (const char *)buf, pswd_cap);
    }
    nvs_close(h);
    if (ssid[0] == '\0' || pswd[0] == '\0') {
        ESP_LOGE(TAG, "sta credentials missing in NVS");
        return false;
    }
    ESP_LOGI(TAG, "read NVS WiFi credentials OK, ssid=%s", ssid);
    return true;
}

static bool wifi_connect_saved(void)
{
    if (s_wifi_inited) esp_wifi_stop();
    s_wifi_has_ip = false;

    char ssid[36] = {0}, pswd[68] = {0};
    if (!read_sta_credentials(ssid, sizeof(ssid), pswd, sizeof(pswd))) return false;

    if (!s_wifi_inited) {
        esp_netif_init();
        esp_event_loop_create_default();
        esp_netif_create_default_wifi_sta();
        s_wifi_eg = xEventGroupCreate();
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        if (esp_wifi_init(&cfg) != ESP_OK) return false;
        esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL);
        esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL);
        s_wifi_inited = true;
    }
    if (s_wifi_eg) xEventGroupClearBits(s_wifi_eg, WIFI_IP_BIT);

    esp_wifi_set_storage(WIFI_STORAGE_RAM); /* critical: never persist STA config to NVS */
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pswd, sizeof(wc.sta.password));
    esp_wifi_set_mode(WIFI_MODE_STA);
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_wifi_start();
    esp_wifi_connect();

    EventBits_t bits = xEventGroupWaitBits(s_wifi_eg, WIFI_IP_BIT, pdFALSE, pdTRUE, pdMS_TO_TICKS(15000));
    return (bits & WIFI_IP_BIT) != 0;
}

/* ---------------- Encoding / HTTP helpers ---------------- */

static void extract_uin(const char *cookie, char *out, size_t cap)
{
    const char *p = strstr(cookie, "uin=");
    if (!p) { strlcpy(out, "0", cap); return; }
    p += 4;
    size_t n = 0;
    while (*p && *p != ';' && n + 1 < cap) {
        if (*p >= '0' && *p <= '9') out[n++] = *p;
        p++;
    }
    out[n] = '\0';
    if (n == 0) strlcpy(out, "0", cap);
}

static void url_encode(const char *in, char *out, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t j = 0;
    for (const unsigned char *p = (const unsigned char *)in; *p && j + 4 < cap; p++) {
        unsigned char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out[j++] = (char)c;
        } else {
            out[j++] = '%'; out[j++] = hex[c >> 4]; out[j++] = hex[c & 0x0F];
        }
    }
    out[j] = '\0';
}

static void json_escape(const char *in, char *out, size_t cap)
{
    size_t j = 0;
    for (const char *p = in; *p && j + 7 < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') { out[j++] = '\\'; out[j++] = (char)c; }
        else if (c >= 0x20) out[j++] = (char)c;
    }
    out[j] = '\0';
}

static void xml_escape(const char *in, char *out, size_t cap)
{
    size_t j = 0;
    for (const char *p = in; *p && j + 6 < cap; p++) {
        if (*p == '&') { memcpy(out + j, "&amp;", 5); j += 5; }
        else if (*p == '<') { memcpy(out + j, "&lt;", 4); j += 4; }
        else if (*p == '>') { memcpy(out + j, "&gt;", 4); j += 4; }
        else out[j++] = *p;
    }
    out[j] = '\0';
}

static size_t http_get_body(const char *url, const char *referer, char *buf, size_t cap)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 10000,
        .buffer_size = 2048,
        .buffer_size_tx = 4096,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return 0;
    esp_http_client_set_header(client, "User-Agent", "Mozilla/5.0");
    esp_http_client_set_header(client, "Referer", referer);
    if (QQ_MUSIC_COOKIE[0]) esp_http_client_set_header(client, "Cookie", QQ_MUSIC_COOKIE);

    size_t used = 0;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        esp_http_client_fetch_headers(client);
        int status = esp_http_client_get_status_code(client);
        if (status == 200) {
            while (used + 1 < cap) {
                int n = esp_http_client_read(client, buf + used, (int)(cap - 1 - used));
                if (n <= 0) break;
                used += (size_t)n;
            }
        } else {
            ESP_LOGW(TAG, "http GET status=%d", status);
        }
    } else {
        ESP_LOGW(TAG, "http GET open failed");
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (buf && cap > 0) buf[used] = '\0';
    return used;
}

static int soap_call(const char *path, const char *service, const char *action, const char *inner,
                     char *resp, size_t resp_cap)
{
    char url[128];
    snprintf(url, sizeof(url), SPEAKER_HTTP_BASE "%s", path);
    size_t body_cap = strlen(inner) + 512;
    char *body = (char *)malloc(body_cap);
    if (!body) return -1;
    int blen = snprintf(body, body_cap,
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>"
        "<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\">"
        "<s:Body><u:%s xmlns:u=\"%s\">%s</u:%s></s:Body></s:Envelope>",
        action, service, inner, action);

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 8000,
        .buffer_size = 2048,
        .buffer_size_tx = 4096,
    };
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) { free(body); return -1; }
    esp_http_client_set_header(client, "Content-Type", "text/xml; charset=\"utf-8\"");
    char action_hdr[160];
    snprintf(action_hdr, sizeof(action_hdr), "\"%s#%s\"", service, action);
    esp_http_client_set_header(client, "SOAPAction", action_hdr);
    esp_http_client_set_header(client, "Connection", "close");

    int status = -1;
    if (esp_http_client_open(client, blen) == ESP_OK) {
        int off = 0;
        while (off < blen) {
            int w = esp_http_client_write(client, body + off, blen - off);
            if (w <= 0) break;
            off += w;
        }
        esp_http_client_fetch_headers(client);
        status = esp_http_client_get_status_code(client);
        if (resp && resp_cap > 1) {
            size_t used = 0;
            while (used + 1 < resp_cap) {
                int n = esp_http_client_read(client, resp + used, (int)(resp_cap - 1 - used));
                if (n <= 0) break;
                used += (size_t)n;
            }
            resp[used] = '\0';
        }
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    free(body);
    return status;
}

static int soap_transport(const char *action, const char *inner)
{
    return soap_call(AV_CTRL_PATH, AV_SERVICE, action, inner, s_soap_resp, sizeof(s_soap_resp));
}

static int soap_qplay(const char *action, const char *inner)
{
    return soap_call(QP_CTRL_PATH, QP_SERVICE, action, inner, s_soap_resp, sizeof(s_soap_resp));
}

/* ---------------- QQ Music favorite fetch + vkey ---------------- */

static int fetch_playable_items(track_item_t *items, int max_items)
{
    char uin[16];
    extract_uin(QQ_MUSIC_COOKIE, uin, sizeof(uin));
    s_fetch_buf = (char *)malloc(FETCH_JSON_CAP);
    if (!s_fetch_buf) {
        ESP_LOGE(TAG, "fetch buffer alloc failed, free_internal=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        return -1;
    }

    static raw_song_t raws[FETCH_PAGE_SIZE];
    int count = 0;

    for (int begin = 0; begin < FETCH_PAGE_SIZE * 2 && count < max_items && !s_stop; begin += FETCH_PAGE_SIZE) {
        char body_json[512];
        snprintf(body_json, sizeof(body_json),
            "{\"comm\":{\"uin\":%s,\"format\":\"json\",\"ct\":24,\"cv\":0},"
            "\"req_0\":{\"module\":\"music.srfDissInfo.aiDissInfo\",\"method\":\"uniform_get_Dissinfo\","
            "\"param\":{\"disstid\":%s,\"song_begin\":%d,\"song_num\":%d,\"orderlist\":1,\"pic_dpi\":0,\"userinfo\":0}}}",
            uin, QQ_FAV_TID, begin, FETCH_PAGE_SIZE);
        char *enc = (char *)malloc(2048);
        char *url = (char *)malloc(3072);
        if (!enc || !url) { free(enc); free(url); break; }
        url_encode(body_json, enc, 2048);
        snprintf(url, 3072,
            "http://u.y.qq.com/cgi-bin/musicu.fcg?format=json&loginUin=%s&hostUin=0&inCharset=utf8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&data=%s",
            uin, enc);
        char referer[96];
        snprintf(referer, sizeof(referer), "https://y.qq.com/n/ryqq/playlist/%s", QQ_FAV_TID);
        size_t got = http_get_body(url, referer, s_fetch_buf, FETCH_JSON_CAP);
        free(enc);
        free(url);
        if (got == 0) continue;

        cJSON *root = cJSON_Parse(s_fetch_buf);
        if (!root) { ESP_LOGW(TAG, "playlist json parse failed (%u bytes)", (unsigned)got); continue; }
        cJSON *req0 = cJSON_GetObjectItem(root, "req_0");
        cJSON *data = cJSON_GetObjectItem(req0, "data");
        cJSON *songlist = cJSON_GetObjectItem(data, "songlist");
        int n = cJSON_IsArray(songlist) ? cJSON_GetArraySize(songlist) : 0;
        if (n > FETCH_PAGE_SIZE) n = FETCH_PAGE_SIZE;

        int raw_count = 0;
        for (int i = 0; i < n; i++) {
            const cJSON *s = cJSON_GetArrayItem(songlist, i);
            const cJSON *mid = cJSON_GetObjectItem(s, "mid");
            const cJSON *nm = cJSON_GetObjectItem(s, "name");
            if (!cJSON_IsString(mid) || !mid->valuestring) continue;
            raw_song_t *r = &raws[raw_count++];
            memset(r, 0, sizeof(*r));
            strlcpy(r->mid, mid->valuestring, sizeof(r->mid));
            if (cJSON_IsString(nm)) strlcpy(r->title, nm->valuestring, sizeof(r->title));
            cJSON *singers = cJSON_GetObjectItem(s, "singer");
            if (cJSON_IsArray(singers)) {
                for (int k = 0; k < cJSON_GetArraySize(singers); k++) {
                    const cJSON *sn = cJSON_GetObjectItem(cJSON_GetArrayItem(singers, k), "name");
                    if (cJSON_IsString(sn) && sn->valuestring) {
                        if (r->artist[0]) strlcat(r->artist, "/", sizeof(r->artist));
                        strlcat(r->artist, sn->valuestring, sizeof(r->artist));
                    }
                }
            }
            const cJSON *alb = cJSON_GetObjectItem(s, "album");
            if (cJSON_IsObject(alb)) {
                const cJSON *an = cJSON_GetObjectItem(alb, "name");
                if (cJSON_IsString(an)) strlcpy(r->album, an->valuestring, sizeof(r->album));
            }
            const cJSON *sid = cJSON_GetObjectItem(s, "id");
            snprintf(r->songid, sizeof(r->songid), "%d", cJSON_IsNumber(sid) ? sid->valueint : 0);
            const cJSON *iv = cJSON_GetObjectItem(s, "interval");
            r->interval = cJSON_IsNumber(iv) ? iv->valueint : 180;
        }
        cJSON_Delete(root); /* free JSON tree before next request */

        if (raw_count == 0) {
            ESP_LOGW(TAG, "no songs parsed on begin=%d", begin);
            break;
        }

        /* Build vkey request for raws[0..raw_count-1] */
        char mids_json[512] = {0};
        size_t mj = 0;
        for (int i = 0; i < raw_count; i++) {
            int w = snprintf(mids_json + mj, sizeof(mids_json) - mj, "%s\"%s\"", i ? "," : "", raws[i].mid);
            mj += (size_t)w;
        }
        char songtypes[96] = {0};
        size_t sj = 0;
        for (int i = 0; i < raw_count; i++) sj += (size_t)snprintf(songtypes + sj, sizeof(songtypes) - sj, "%s0", i ? "," : "");

        char vparam[1200], vbody[1600], *vurl = (char *)malloc(4096), *venc = (char *)malloc(2400);
        if (!vurl || !venc) { free(vurl); free(venc); break; }
        snprintf(vparam, sizeof(vparam),
            "{\"guid\":\"2796982635\",\"songmid\":[%s],\"songtype\":[%s],\"uin\":\"%s\",\"loginflag\":1,\"platform\":\"20\"}",
            mids_json, songtypes, uin);
        snprintf(vbody, sizeof(vbody),
            "{\"req_0\":{\"module\":\"vkey.GetVkeyServer\",\"method\":\"CgiGetVkey\",\"param\":%s},\"comm\":{\"uin\":%s,\"format\":\"json\",\"ct\":24,\"cv\":0}}",
            vparam, uin);
        url_encode(vbody, venc, 2400);
        snprintf(vurl, 4096,
            "http://u.y.qq.com/cgi-bin/musicu.fcg?-=getplaysongvkey&g_tk=5381&loginUin=%s&hostUin=0&format=json&inCharset=utf8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&data=%s",
            uin, venc);
        free(venc);

        size_t vgot = http_get_body(vurl, "https://y.qq.com/", s_fetch_buf, FETCH_JSON_CAP);
        free(vurl);
        if (vgot == 0) continue;

        cJSON *vroot = cJSON_Parse(s_fetch_buf);
        if (!vroot) continue;
        cJSON *vd = cJSON_GetObjectItem(cJSON_GetObjectItem(vroot, "req_0"), "data");
        cJSON *sip = cJSON_GetObjectItem(vd, "sip");
        cJSON *mi = cJSON_GetObjectItem(vd, "midurlinfo");

        char domain[128] = {0};
        if (cJSON_IsArray(sip)) {
            for (int i = 0; i < cJSON_GetArraySize(sip); i++) {
                const cJSON *it = cJSON_GetArrayItem(sip, i);
                if (cJSON_IsString(it) && it->valuestring) {
                    if (domain[0] == '\0') strlcpy(domain, it->valuestring, sizeof(domain));
                    if (strncmp(it->valuestring, "http://ws", 9) != 0) {
                        strlcpy(domain, it->valuestring, sizeof(domain));
                        break;
                    }
                }
            }
        }

        int page_ok = 0;
        if (cJSON_IsArray(mi) && domain[0]) {
            for (int i = 0; i < raw_count && count < max_items; i++) {
                for (int k = 0; k < cJSON_GetArraySize(mi); k++) {
                    const cJSON *info = cJSON_GetArrayItem(mi, k);
                    const cJSON *sm = cJSON_GetObjectItem(info, "songmid");
                    const cJSON *pu = cJSON_GetObjectItem(info, "purl");
                    if (cJSON_IsString(sm) && strcmp(sm->valuestring, raws[i].mid) == 0 &&
                        cJSON_IsString(pu) && pu->valuestring && pu->valuestring[0]) {
                        track_item_t *dst = &items[count];
                        memset(dst, 0, sizeof(*dst));
                        strlcpy(dst->title, raws[i].title, sizeof(dst->title));
                        strlcpy(dst->artist, raws[i].artist, sizeof(dst->artist));
                        strlcpy(dst->album, raws[i].album, sizeof(dst->album));
                        strlcpy(dst->songid, raws[i].songid, sizeof(dst->songid));
                        dst->duration_sec = raws[i].interval > 0 ? raws[i].interval : 180;
                        snprintf(dst->url, sizeof(dst->url), "%s%s", domain, pu->valuestring);
                        count++;
                        page_ok++;
                        break;
                    }
                }
            }
        }
        cJSON_Delete(vroot);
        ESP_LOGI(TAG, "page begin=%d -> playable %d, total queue %d (internal heap %u)",
                 begin, page_ok, count, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        if (page_ok == 0) break;
        if (count >= QUEUE_MAX_TRACKS) break;
    }

    free(s_fetch_buf);
    s_fetch_buf = NULL;
    return count;
}

/* ---------------- QPlay push ---------------- */

static bool push_queue_to_speaker(const track_item_t *items, int count)
{
    /* Build TracksMetaData JSON string in a temporary buffer */
    size_t json_cap = (size_t)count * 1024 + 128;
    char *tj = (char *)malloc(json_cap);
    char *tj_esc = (char *)malloc(json_cap * 2);
    char *inner = (char *)malloc(json_cap * 2 + 256);
    if (!tj || !tj_esc || !inner) {
        free(tj); free(tj_esc); free(inner);
        return false;
    }

    size_t pos = 0;
    pos += (size_t)snprintf(tj + pos, json_cap - pos, "{\"TracksMetaData\":[");
    for (int i = 0; i < count; i++) {
        char et[220], ea[220], eal[220], eu[800];
        json_escape(items[i].title, et, sizeof(et));
        json_escape(items[i].artist, ea, sizeof(ea));
        json_escape(items[i].album, eal, sizeof(eal));
        json_escape(items[i].url, eu, sizeof(eu));
        int sec = items[i].duration_sec;
        int w = snprintf(tj + pos, json_cap - pos,
            "%s{\"trackURIs\":[\"%s\"],\"title\":\"%s\",\"creator\":\"%s\",\"album\":\"%s\","
            "\"albumArtURI\":\"\",\"songID\":\"%s\",\"duration\":\"%02d:%02d:%02d\","
            "\"protocolInfo\":\"http-get:*:audio/aac:DLNA.ORG_PN=AAC;DLNA.ORG_OP=01;\",\"lyric\":\"\",\"tag\":\"\"}",
            i ? "," : "", eu, et, ea, eal, items[i].songid, sec / 3600, (sec % 3600) / 60, sec % 60);
        if (w > 0) pos += (size_t)w;
    }
    snprintf(tj + pos, json_cap - pos, "]}");
    xml_escape(tj, tj_esc, json_cap * 2);
    free(tj);

    soap_transport("SetAVTransportURI", "<InstanceID>0</InstanceID><CurrentURI>qplay://1</CurrentURI><CurrentURIMetaData></CurrentURIMetaData>");
    if (s_stop) goto fail;
    snprintf(inner, json_cap * 2 + 256,
        "<QueueID>1</QueueID><StartingIndex>-1</StartingIndex><NextIndex>1</NextIndex><TracksMetaData>%s</TracksMetaData>", tj_esc);
    free(tj_esc);
    tj_esc = NULL;

    if (soap_qplay("SetTracksInfo", inner) != 200) goto fail;
    soap_transport("SetPlayMode", "<InstanceID>0</InstanceID><NewPlayMode>REPEAT_ALL</NewPlayMode>");
    if (soap_transport("Play", "<InstanceID>0</InstanceID><Speed>1</Speed>") != 200) goto fail;
    free(inner);
    return true;

fail:
    free(tj_esc);
    free(inner);
    return false;
}

/* ---------------- Worker task (all network IO here, never in UI loop) ---------------- */

static void music_worker_task(void *arg)
{
    (void)arg;
    ESP_LOGI(TAG, "worker start, internal heap=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));

    set_status(UI_ST_WIFI, "正在连接WiFi");
    if (s_stop || !wifi_connect_saved()) {
        if (!s_stop) set_status(UI_ST_ERR, "WiFi连接失败");
        goto done;
    }
    ESP_LOGI(TAG, "WiFi connected, internal heap=%u", (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    set_status(UI_ST_FETCH, "正在加载收藏歌单");
    int count = fetch_playable_items(s_items, QUEUE_MAX_TRACKS);
    if (s_stop) goto done;
    if (count <= 0) {
        set_status(UI_ST_ERR, "未取到歌曲链接 请更新Cookie");
        goto done;
    }

    set_status(UI_ST_PUSH, "正在推送到音箱");
    s_track_count = count;
    s_cur_track = 1;
    s_paused = false;
    if (!push_queue_to_speaker(s_items, count)) {
        if (!s_stop) set_status(UI_ST_ERR, "音箱连接失败");
        goto done;
    }

    s_queue_gen++;
    strlcpy(s_title_text, s_items[0].title, sizeof(s_title_text));
    strlcpy(s_artist_text, s_items[0].artist, sizeof(s_artist_text));
    set_status(UI_ST_PLAY, "播放中");
    s_paused = false;

    int tick = 0;
    while (!s_stop) {
        vTaskDelay(pdMS_TO_TICKS(200));
        if (s_stop) break;

        int cmd = s_cmd;
        if (cmd != CMD_NONE) {
            s_cmd = CMD_NONE;
            if (cmd == CMD_TOGGLE) {
                if (s_paused) {
                    if (soap_transport("Play", "<InstanceID>0</InstanceID><Speed>1</Speed>") == 200) {
                        s_paused = false;
                        s_ui_state = UI_ST_PLAY;
                        strlcpy(s_status_text, "播放中", sizeof(s_status_text));
                    }
                } else {
                    if (soap_transport("Pause", "<InstanceID>0</InstanceID>") == 200) {
                        s_paused = true;
                        strlcpy(s_status_text, "已暂停", sizeof(s_status_text));
                    }
                }
            } else if (cmd == CMD_NEXT && s_track_count > 0) {
                int next_idx = (s_cur_track % s_track_count) + 1;
                char inner[96];
                snprintf(inner, sizeof(inner), "<InstanceID>0</InstanceID><Unit>TRACK_NR</Unit><Target>%d</Target>", next_idx);
                if (soap_transport("Seek", inner) == 200) {
                    s_cur_track = next_idx;
                    if (next_idx >= 1 && next_idx <= s_track_count) {
                        strlcpy(s_title_text, s_items[next_idx - 1].title, sizeof(s_title_text));
                        strlcpy(s_artist_text, s_items[next_idx - 1].artist, sizeof(s_artist_text));
                    }
                    s_paused = false;
                    s_ui_state = UI_ST_PLAY;
                    strlcpy(s_status_text, "播放中", sizeof(s_status_text));
                }
            }
            tick = 0;
            continue;
        }

        /* Every 3s sync current track/state from speaker so auto-advance is reflected */
        if (++tick >= 15) {
            tick = 0;
            if (soap_transport("GetPositionInfo", "<InstanceID>0</InstanceID>") == 200) {
                const char *tp = strstr(s_soap_resp, "<Track>");
                if (tp) {
                    int tr = atoi(tp + 7);
                    if (tr >= 1 && tr <= s_track_count) {
                        s_cur_track = tr;
                        strlcpy(s_title_text, s_items[tr - 1].title, sizeof(s_title_text));
                        strlcpy(s_artist_text, s_items[tr - 1].artist, sizeof(s_artist_text));
                    }
                }
            }
            if (soap_transport("GetTransportInfo", "<InstanceID>0</InstanceID>") == 200) {
                bool paused = strstr(s_soap_resp, "<CurrentTransportState>PAUSED_PLAYBACK</CurrentTransportState>") != NULL;
                s_paused = paused;
                strlcpy(s_status_text, paused ? "已暂停" : "播放中", sizeof(s_status_text));
            }
        }
    }

done:
    if (s_wifi_inited) esp_wifi_stop();
    free((void *)s_items);
    s_items = NULL;
    s_task_running = false;
    ESP_LOGI(TAG, "worker exit");
    vTaskDelete(NULL);
}

/* ---------------- Music UI screen (non-blocking 25ms loop) ---------------- */

static void draw_music_screen(void)
{
    btn_t btns[3] = {
        { .x = 8,   .y = 184, .w = 64, .h = 44, .title = s_paused ? "继续" : "暂停", .sub = NULL, .color = C_BLUE },
        { .x = 80,  .y = 184, .w = 80, .h = 44, .title = "下一首", .sub = NULL, .color = C_GREEN },
        { .x = 168, .y = 184, .w = 64, .h = 44, .title = "返回",   .sub = NULL, .color = C_DARKBLUE },
    };
    ui_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
    ui_draw_text_center(10, "我的收藏", C_TEXT);
    ui_draw_text_center(42, s_status_text, s_ui_state == UI_ST_ERR ? C_RED : C_MUTED);

    if (s_title_text[0]) {
        ui_draw_text_fit(8, 82, s_title_text, 224, C_TEXT);
        ui_draw_text_fit(8, 116, s_artist_text, 224, C_MUTED);
    }
    for (int i = 0; i < 3; i++) ui_draw_button(&btns[i], false);
    ui_flush();
}

void music_mode_run(void)
{
    s_items = (track_item_t *)malloc(sizeof(track_item_t) * QUEUE_MAX_TRACKS);
    s_stop = false;
    s_cmd = CMD_NONE;
    s_paused = false;
    s_title_text[0] = '\0';
    s_artist_text[0] = '\0';
    set_status(UI_ST_INIT, "准备中");

    draw_music_screen();
    s_task_running = true;
    if (!s_items || xTaskCreate(music_worker_task, "qq_music", 12288, NULL, 4, NULL) != pdPASS) {
        set_status(UI_ST_ERR, "内存不足无法启动");
        s_task_running = false;
    }

    int last_drawn_state = -1;
    bool last_drawn_paused = s_paused;
    char last_drawn_title[128] = "";
    char last_drawn_artist[128] = "";
    char last_drawn_status[96] = "";
    strlcpy(last_drawn_status, s_status_text, sizeof(last_drawn_status));
    int64_t last_draw_ms = 0;

    while (true) {
        btn_t btns[3] = {
            { .x = 8,   .y = 184, .w = 64, .h = 44, .title = s_paused ? "继续" : "暂停", .sub = NULL, .color = C_BLUE },
            { .x = 80,  .y = 184, .w = 80, .h = 44, .title = "下一首", .sub = NULL, .color = C_GREEN },
            { .x = 168, .y = 184, .w = 64, .h = 44, .title = "返回",   .sub = NULL, .color = C_DARKBLUE },
        };
        int ev = ui_poll_input(btns, 3, false);
        bool want_exit = false;
        if (ev == 20) s_cmd = CMD_TOGGLE;
        else if (ev == 21 || ev == 4) s_cmd = CMD_NEXT; /* touch next or '+'/'BOOT' */
        else if (ev == 22 || ev == 3) want_exit = true; /* touch back or PWR */

        if (want_exit) break;

        int64_t now_ms = (int64_t)(esp_timer_get_time() / 1000);
        bool changed = (s_ui_state != last_drawn_state) || (s_paused != last_drawn_paused) ||
                       strcmp(s_title_text, last_drawn_title) != 0 ||
                       strcmp(s_artist_text, last_drawn_artist) != 0 ||
                       strcmp(s_status_text, last_drawn_status) != 0;
        if (changed && now_ms - last_draw_ms > 200) {
            last_drawn_state = s_ui_state;
            last_drawn_paused = s_paused;
            strlcpy(last_drawn_title, s_title_text, sizeof(last_drawn_title));
            strlcpy(last_drawn_artist, s_artist_text, sizeof(last_drawn_artist));
            strlcpy(last_drawn_status, s_status_text, sizeof(last_drawn_status));
            last_draw_ms = now_ms;
            draw_music_screen();
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }

    /* Ask worker to stop and wait for it to release network resources */
    s_stop = true;
    for (int i = 0; i < 100 && s_task_running; i++) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}
