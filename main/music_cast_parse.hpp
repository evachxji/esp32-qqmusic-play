#pragma once
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "cJSON.h"
#include "music_cast_util.hpp"

namespace music_cast {

constexpr int kSrcFav = 0;
constexpr int kSrcRadar = 1;
constexpr int kSrcDaily = 2;
constexpr int kSrcCount = 3;

struct Track {
    std::string title, artist, album, url, songid;
    int dur_sec = 180;
};

struct SongMeta {
    std::string mid, title, artist, album, songid;
    int dur = 180;
    int type = 0;
};

inline int next_source(int cur)
{
    return (cur >= 0 && cur < kSrcCount) ? (cur + 1) % kSrcCount : 0;
}

inline const char *source_label(int src)
{
    if (src == kSrcRadar) return "刷歌";
    if (src == kSrcDaily) return "30首";
    return "收藏";
}

// GET musicu URL for 刷歌(GetRadarSong) and 每日30首(dirid 202), same query style as favorites.
inline std::string build_source_list_url(int src, int page, const std::string &uin)
{
    std::string body;
    if (src == kSrcRadar) {
        int p = page < 1 ? 1 : page;
        body = "{\"comm\":{\"uin\":" + uin + ",\"format\":\"json\",\"ct\":24,\"cv\":0},"
            "\"req_0\":{\"module\":\"music.recommend.TrackRelationServer\",\"method\":\"GetRadarSong\","
            "\"param\":{\"Page\":" + std::to_string(p) + ",\"ReqType\":0,\"FavSongs\":[],\"EntranceSongs\":[]}}}";
    } else if (src == kSrcDaily) {
        body = "{\"comm\":{\"uin\":" + uin + ",\"format\":\"json\",\"ct\":24,\"cv\":0},"
            "\"req_0\":{\"module\":\"music.srfDissInfo.aiDissInfo\",\"method\":\"uniform_get_Dissinfo\","
            "\"param\":{\"dirid\":202,\"optype\":3,\"tag\":1,\"userinfo\":0,\"pic_dpi\":0}}}";
    } else {
        return "";
    }
    return "http://u.y.qq.com/cgi-bin/musicu.fcg?format=json&loginUin=" + uin +
        "&hostUin=0&inCharset=utf8&outCharset=utf-8&notice=0&platform=yqq.json&needNewCode=0&data=" + url_encode(body);
}

// Iterate top-level {...} elements of array named key without building a whole-JSON DOM.
template <typename Fn>
inline int for_each_json_object(const char *buf, size_t len, const char *key, Fn &&fn)
{
    if (!buf || !key || !*key) return 0;
    std::string_view sv(buf, len);
    std::string pat = std::string("\"") + key + "\"";
    size_t p = sv.find(pat);
    if (p == std::string_view::npos) return 0;
    size_t lb = sv.find('[', p + pat.size());
    if (lb == std::string_view::npos) return 0;

    bool in_str = false, esc = false;
    int depth = 0, count = 0;
    size_t obj_start = std::string_view::npos;
    for (size_t i = lb + 1; i < len; ++i) {
        char c = buf[i];
        if (in_str) {
            if (esc) esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"') in_str = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == '{') {
            if (depth == 0) obj_start = i;
            ++depth;
        } else if (c == '}') {
            if (depth > 0) --depth;
            if (depth == 0 && obj_start != std::string_view::npos) {
                fn(buf + obj_start, i + 1 - obj_start);
                ++count;
                obj_start = std::string_view::npos;
            }
        } else if (c == ']' && depth == 0) {
            break;
        }
    }
    return count;
}

// Parse one song object (or {Track:{...}} when wrapped=true) from QQ musicu item.
inline bool parse_song_meta_json(const char *js, size_t len, bool wrapped, SongMeta &out)
{
    cJSON *root = cJSON_ParseWithLength(js, len);
    if (!root) return false;
    const cJSON *s = root;
    if (wrapped) s = cJSON_GetObjectItemCaseSensitive(root, "Track");
    if (!cJSON_IsObject(s)) { cJSON_Delete(root); return false; }

    SongMeta m;
    const cJSON *mid = cJSON_GetObjectItemCaseSensitive(s, "mid");
    if (!cJSON_IsString(mid) || !mid->valuestring || !mid->valuestring[0]) {
        cJSON_Delete(root);
        return false;
    }
    m.mid = mid->valuestring;
    const cJSON *nm = cJSON_GetObjectItemCaseSensitive(s, "name");
    if (!cJSON_IsString(nm)) nm = cJSON_GetObjectItemCaseSensitive(s, "title");
    if (cJSON_IsString(nm) && nm->valuestring) m.title = nm->valuestring;

    cJSON *singers = cJSON_GetObjectItemCaseSensitive(s, "singer");
    if (cJSON_IsArray(singers)) {
        for (int k = 0; k < cJSON_GetArraySize(singers); ++k) {
            const cJSON *sn = cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(singers, k), "name");
            if (cJSON_IsString(sn) && sn->valuestring) {
                if (!m.artist.empty()) m.artist += "/";
                m.artist += sn->valuestring;
            }
        }
    }
    const cJSON *alb = cJSON_GetObjectItemCaseSensitive(s, "album");
    if (cJSON_IsObject(alb)) {
        const cJSON *an = cJSON_GetObjectItemCaseSensitive(alb, "name");
        if (cJSON_IsString(an) && an->valuestring) m.album = an->valuestring;
    }
    const cJSON *sid = cJSON_GetObjectItemCaseSensitive(s, "id");
    if (cJSON_IsNumber(sid)) m.songid = std::to_string(sid->valueint);
    const cJSON *iv = cJSON_GetObjectItemCaseSensitive(s, "interval");
    if (cJSON_IsNumber(iv) && iv->valueint > 0) m.dur = iv->valueint;
    const cJSON *tp = cJSON_GetObjectItemCaseSensitive(s, "type");
    if (cJSON_IsNumber(tp)) m.type = tp->valueint;
    cJSON_Delete(root);
    out = std::move(m);
    return true;
}

// Append playable tracks (non-empty purl) for metas from one CgiGetVkey response, in metas order.
inline void parse_vkey_tracks(const char *vjson, size_t vlen, const std::vector<SongMeta> &metas, std::vector<Track> &out)
{
    cJSON *vroot = cJSON_ParseWithLength(vjson, vlen);
    if (!vroot) return;
    const cJSON *vd = cJSON_GetObjectItemCaseSensitive(cJSON_GetObjectItemCaseSensitive(vroot, "req_0"), "data");
    const cJSON *sip = cJSON_GetObjectItemCaseSensitive(vd, "sip");
    const cJSON *mi = cJSON_GetObjectItemCaseSensitive(vd, "midurlinfo");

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
        int mi_n = cJSON_GetArraySize(mi);
        for (const auto &m : metas) {
            for (int k = 0; k < mi_n; ++k) {
                const cJSON *info = cJSON_GetArrayItem(mi, k);
                const cJSON *sm = cJSON_GetObjectItemCaseSensitive(info, "songmid");
                const cJSON *pu = cJSON_GetObjectItemCaseSensitive(info, "purl");
                if (cJSON_IsString(sm) && m.mid == sm->valuestring &&
                    cJSON_IsString(pu) && pu->valuestring && pu->valuestring[0]) {
                    out.push_back(Track{m.title, m.artist, m.album, domain + pu->valuestring, m.songid, m.dur});
                    break;
                }
            }
        }
    }
    cJSON_Delete(vroot);
}

} // namespace music_cast
