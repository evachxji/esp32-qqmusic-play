#pragma once
#include "systems/phone/esp_brookesia_phone_app.hpp"
#include "lvgl.h"

namespace esp_brookesia::apps {

class MusicCastApp : public systems::phone::App {
public:
    static MusicCastApp *requestInstance();
    ~MusicCastApp() override;

protected:
    bool init() override { return true; }
    bool run() override;
    bool back() override;
    bool close() override;
    bool deinit() override { return close(); }
    bool pause() override;
    bool resume() override;

private:
    MusicCastApp();
    static MusicCastApp *instance_;
    static void poll(lv_timer_t *);
    static void on_toggle(lv_event_t *);
    static void on_next(lv_event_t *);
    static void on_exit(lv_event_t *);
    static void on_mode(lv_event_t *);
    static void on_source_cycle(lv_event_t *);

    lv_obj_t *root_ = nullptr;
    lv_obj_t *title_label_ = nullptr;
    lv_obj_t *artist_label_ = nullptr;
    lv_obj_t *time_label_ = nullptr;
    lv_obj_t *status_label_ = nullptr;
    lv_obj_t *vol_bar_ = nullptr;
    bool last_boot_down_ = false;
    bool last_plus_down_ = false;
    int64_t last_vol_key_ms_ = 0;
    lv_obj_t *pause_btn_ = nullptr;
    lv_obj_t *src_lbl_ = nullptr;
    lv_obj_t *qr_panel_ = nullptr;
    lv_obj_t *qr_canvas_ = nullptr;
    lv_obj_t *qr_hint_label_ = nullptr;
    lv_obj_t *spinner_ = nullptr;
    lv_obj_t *bat_label_ = nullptr;
    lv_obj_t *bat_icon_ = nullptr;
    int last_bat_state_ = -1;
    int last_bat_pct_ = -1;
    int64_t next_bat_read_ms_ = 0;
    int64_t bat_hide_until_ms_ = 0;
    bool last_loading_view_ = false;
    uint16_t *qr_buf_ = nullptr;
    int shown_qr_seq_ = -1;
    int last_source_ = 0;
    lv_obj_t *pause_lbl_ = nullptr;
    lv_obj_t *mode_img_ = nullptr;
    bool last_random_mode_ = false;
    bool mode_inited_ = false;
    // Single top status slot: newest event overwrites previous one; auto-clears after 2s.
    enum class TopStatus { kNone, kVol, kMode, kPause, kSource };
    TopStatus top_status_ = TopStatus::kNone;
    bool toast_random_ = false;
    bool toast_pause_ = false;
    int64_t top_status_until_ms_ = 0;
    lv_timer_t *timer_ = nullptr;
};
}
