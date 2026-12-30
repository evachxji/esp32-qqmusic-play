#include "music_cast_parse.hpp"
#include <cassert>
#include <cstdio>
#include <string>

using namespace music_cast;

static std::string make_song(const std::string &mid, const char *name, const char *singer, int dur, int type = 0)
{
    return std::string("{\"mid\":\"") + mid + "\",\"name\":\"" + name +
        "\",\"desc\":\"brace } ] quote \\\" backslash \\\\ tail\",\"singer\":[{\"name\":\"" + singer +
        "\"},{\"name\":\"和声\"}],\"album\":{\"name\":\"ALB_" + name + "\",\"pic\":\"http://x/y.jpg\"},\"id\":12345,\"interval\":" +
        std::to_string(dur) + ",\"type\":" + std::to_string(type) + ",\"pad\":\"" + std::string(4500, 'a') + "\"}";
}

int main()
{
    assert(next_source(0) == 1);
    assert(next_source(1) == 2);
    assert(next_source(2) == 0);
    assert(next_source(99) == 0);
    assert(std::string(source_label(kSrcFav)) == "收藏");
    assert(std::string(source_label(kSrcRadar)) == "刷歌");
    assert(std::string(source_label(kSrcDaily)) == "30首");

    std::string u_d = build_source_list_url(kSrcDaily, 1, "510453923");
    assert(u_d.find("musicu.fcg") != std::string::npos);
    assert(u_d.find("loginUin=510453923") != std::string::npos);
    assert(u_d.find("uniform_get_Dissinfo") != std::string::npos);
    assert(u_d.find("%22dirid%22%3A202") != std::string::npos);
    std::string u_r = build_source_list_url(kSrcRadar, 7, "510453923");
    assert(u_r.find("GetRadarSong") != std::string::npos);
    assert(u_r.find("%22Page%22%3A7") != std::string::npos);

    // Large daily30-like payload (> 130 KB, 30 songs with tricky strings) -> exact 30 objects
    std::string big = "{\"req_0\":{\"code\":0,\"data\":{\"dirinfo\":{\"title\":\"每日30首\"},\"songlist\":[";
    for (int i = 0; i < 30; ++i) {
        if (i) big += ",";
        big += make_song("MID" + std::to_string(i), ("歌" + std::to_string(i)).c_str(), "歌手", 180 + i, 0);
    }
    big += "]}}}";
    assert(big.size() > 130000);

    int cnt = 0;
    std::vector<SongMeta> metas;
    for_each_json_object(big.data(), big.size(), "songlist", [&](const char *p, size_t n) {
        SongMeta m;
        if (parse_song_meta_json(p, n, false, m)) metas.push_back(m);
        ++cnt;
    });
    assert(cnt == 30);
    assert(metas.size() == 30);
    assert(metas[0].mid == "MID0" && metas[0].title == "歌0" && metas[0].artist == "歌手/和声");
    assert(metas[0].album == "ALB_歌0" && metas[0].dur == 180 && metas[0].songid == "12345");
    assert(metas[29].mid == "MID29" && metas[29].dur == 209);

    std::string rj = "{\"VecSongs\":[{\"Track\":" + make_song("RM1", "雷达歌", "歌手A", 200, 13) + ",\"Tj\":{}}," +
        "{\"Track\":" + make_song("RM2", "雷达歌2", "歌手B", 201) + "},{\"Tj\":{}}],\"HasMore\":true}";
    std::vector<SongMeta> rmetas;
    for_each_json_object(rj.data(), rj.size(), "VecSongs", [&](const char *p, size_t n) {
        SongMeta m;
        if (parse_song_meta_json(p, n, true, m)) rmetas.push_back(m);
    });
    assert(rmetas.size() == 2);
    assert(rmetas[0].mid == "RM1" && rmetas[0].type == 13 && rmetas[1].title == "雷达歌2" && rmetas[1].artist == "歌手B/和声");

    std::string vj = "{\"req_0\":{\"data\":{\"sip\":[\"http://ws.stream.qqmusic.qq.com/\",\"https://a.kugou.com/\",\"http://other/\"],"
        "\"midurlinfo\":[{\"songmid\":\"MID1\",\"purl\":\"C400MID1.m4a\"},{\"songmid\":\"MID0\",\"purl\":\"\"},"
        "{\"songmid\":\"RM1\",\"purl\":\"M500RM1.mp3\"}]}}}";
    std::vector<Track> tracks;
    parse_vkey_tracks(vj.data(), vj.size(), metas, tracks);
    assert(tracks.size() == 1); // MID1 matched, MID0 empty purl skipped
    assert(tracks[0].url == "https://a.kugou.com/C400MID1.m4a" && tracks[0].title == "歌1");
    tracks.clear();
    parse_vkey_tracks(vj.data(), vj.size(), rmetas, tracks);
    assert(tracks.size() == 1);
    assert(tracks[0].url == "https://a.kugou.com/M500RM1.mp3" && tracks[0].title == "雷达歌" && tracks[0].dur_sec == 200);

    std::printf("music_cast_parse tests passed\n");
    return 0;
}
