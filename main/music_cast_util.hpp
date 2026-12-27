#pragma once
#include <cstdio>
#include <string>

namespace music_cast {

inline std::string extract_uin(const char *cookie)
{
    if (!cookie) return "0";
    std::string s(cookie);
    auto pos = s.find("uin=");
    if (pos == std::string::npos) return "0";
    pos += 4;
    std::string uin;
    while (pos < s.size() && s[pos] != ';') {
        if (s[pos] >= '0' && s[pos] <= '9') uin += s[pos];
        ++pos;
    }
    return uin.empty() ? "0" : uin;
}

inline std::string url_encode(const std::string &in)
{
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() * 2);
    for (unsigned char c : in) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            out += '%';
            out += hex[c >> 4];
            out += hex[c & 0x0F];
        }
    }
    return out;
}

inline std::string json_escape(const std::string &in)
{
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        if (c == '"' || c == '\\') { out += '\\'; out += static_cast<char>(c); }
        else if (c >= 0x20) out += static_cast<char>(c);
    }
    return out;
}

inline std::string xml_escape(const std::string &in)
{
    std::string out;
    out.reserve(in.size() + 16);
    for (char c : in) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

inline std::string format_hms(int sec)
{
    if (sec < 0) sec = 0;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d:%02d", sec / 3600, (sec % 3600) / 60, sec % 60);
    return buf;
}

inline std::string format_mmss(int sec)
{
    if (sec < 0) sec = 0;
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%02d:%02d", (sec % 3600) / 60, sec % 60);
    return buf;
}

inline int parse_hms(const std::string &s)
{
    int h = 0, m = 0, sec = 0;
    if (std::sscanf(s.c_str(), "%d:%d:%d", &h, &m, &sec) == 3) return h * 3600 + m * 60 + sec;
    return 0;
}

} // namespace music_cast
