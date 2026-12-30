#pragma once
#include <cstddef>

namespace music_cast {

enum class State { kIdle, kConnecting, kLoading, kPushing, kPlaying, kPaused, kError };

struct Snapshot {
    State state;
    int track;        // 1-based current track in speaker queue
    int track_count;  // internal queue count (for wrap-around, not displayed)
    int pos_sec;      // current playback position (seconds)
    int dur_sec;      // current track duration (seconds)
    int error_code;   // non-zero when state == kError
    int volume;       // speaker volume 0..100 (-1 if unknown)
    bool random_mode; // true=random/shuffle, false=repeat-all loop
    int source = 0;   // 0=收藏 1=刷歌 2=30首
};

Snapshot snapshot();
void get_now_meta(char *title, size_t tcap, char *artist, size_t acap);
void start();
void stop();
void stop_playback(); // stop worker AND send Pause+Stop to speaker on exit
void toggle_pause();
void next_track();
void change_volume(int delta);
void toggle_play_mode();
int cycle_source();   // cycle 收藏->刷歌->30首 and push to speaker immediately

} // namespace music_cast
