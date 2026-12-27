#include "music_cast_util.hpp"
#include <cassert>
#include <cstdio>
#include <string>

int main()
{
    using namespace music_cast;
    assert(extract_uin("foo=1; uin=o510453923; bar=2") == "510453923");
    assert(extract_uin("uin=510453923") == "510453923");
    assert(extract_uin("bar=1") == "0");
    assert(url_encode("{\"a\":1&b=\"}\"}") == "%7B%22a%22%3A1%26b%3D%22%7D%22%7D");
    assert(xml_escape("http://a/b?guid=1&vkey=2") == "http://a/b?guid=1&amp;vkey=2");
    assert(xml_escape("a<b&c>d") == "a&lt;b&amp;c&gt;d");
    assert(json_escape("say \"hi\"\\") == "say \\\"hi\\\"\\\\");
    assert(format_hms(192) == "00:03:12");
    assert(format_mmss(80) == "01:20");
    assert(parse_hms("00:03:12") == 192);
    assert(parse_hms("01:20:00") == 4800);
    std::printf("music_cast_util tests passed\n");
    return 0;
}
