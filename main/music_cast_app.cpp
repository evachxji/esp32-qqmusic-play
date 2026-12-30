#include "music_cast_app.hpp"
#include "music_cast_ctrl.hpp"
#include "music_cast_parse.hpp"
#include "music_cast_util.hpp"
#include "music_cast_icons.h"
#include "battery_level.hpp"
#include "systems/phone/assets/esp_brookesia_phone_assets.h"
#include "power.hpp"

#include <cstdio>
#include <cstring>

extern "C" { LV_FONT_DECLARE(lv_font_qq_cjk_16); }

#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"

namespace {
constexpr uint32_t BG = 0x141c28, BLUE = 0x2563eb, GREEN = 0x16a34a, ACCENT = 0xd84343, MUTED = 0x9fb0c7;
constexpr uint32_t BTN_BG = 0x263449, PURPLE = 0x7c3aed, TEAL = 0x0d9488;

/* Match app_ui::box pattern: clear brookesia theme styles first so positions & colors are exact. */
lv_obj_t *make_box(lv_obj_t *parent, int x, int y, int w, int h, uint32_t color, int radius, bool clickable)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_style_opa(o, LV_OPA_COVER, 0);
    lv_obj_remove_flag(o, static_cast<lv_obj_flag_t>(LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE));
    if (clickable) {
        lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_style_bg_color(o, lv_color_hex(0x3b82f6), LV_STATE_PRESSED);
    }
    return o;
}

lv_obj_t *make_label(lv_obj_t *parent, const char *text, int x, int y, int w, const lv_font_t *font, uint32_t color, bool center = true)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    if (w > 0) lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(l, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(l, 0, 0);
    if (center) lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(l, text);
    lv_obj_remove_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return l;
}

lv_obj_t *make_btn(lv_obj_t *parent, int x, int y, int w, int h, const char *title, const lv_font_t *font, uint32_t color, lv_event_cb_t cb, void *ctx, lv_obj_t **lbl_out = nullptr)
{
    lv_obj_t *b = make_box(parent, x, y, w, h, color, 10, true);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ctx);
    if (title) {
        lv_obj_t *l = make_label(b, title, 0, 0, 0, font, 0xffffff);
        lv_obj_center(l);
        if (lbl_out) *lbl_out = l;
    }
    return b;
}
} // namespace

namespace esp_brookesia::apps {

MusicCastApp *MusicCastApp::instance_ = nullptr;
MusicCastApp *MusicCastApp::requestInstance()
{
    if (!instance_) instance_ = new MusicCastApp();
    return instance_;
}
MusicCastApp::MusicCastApp() : App("QQ Fav", &music_cast_icons::app_icon, true, false, false) {}
MusicCastApp::~MusicCastApp() { instance_ = nullptr; }

bool MusicCastApp::run()
{
    ESP_LOGI("qq_ui", "run() enter");
    root_ = make_box(lv_screen_active(), 0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG, 0, false);

    // Top single status slot: temporary volume bar OR toast text (never both, never persistent Vol text)
    vol_bar_ = lv_bar_create(root_);
    lv_obj_set_size(vol_bar_, 100, 12);
    lv_obj_set_pos(vol_bar_, 8, 18);
    lv_obj_set_style_radius(vol_bar_, 6, LV_PART_MAIN);
    lv_obj_set_style_bg_color(vol_bar_, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(vol_bar_, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(vol_bar_, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(vol_bar_, 0, LV_PART_MAIN);
    lv_obj_set_style_radius(vol_bar_, 6, LV_PART_INDICATOR);
    lv_obj_set_style_bg_color(vol_bar_, lv_color_hex(0x22c55e), LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(vol_bar_, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(vol_bar_, 0, 100);
    lv_bar_set_value(vol_bar_, 0, LV_ANIM_OFF);
    lv_obj_add_flag(vol_bar_, LV_OBJ_FLAG_HIDDEN);

    status_label_ = make_label(root_, "", 2, 11, 112, &lv_font_qq_cjk_16, 0xffffff);
    lv_label_set_long_mode(status_label_, LV_LABEL_LONG_DOT);
    bat_icon_ = lv_image_create(root_);
    lv_image_set_src(bat_icon_, &esp_brookesia_image_large_status_bar_battery_level4_36_36);
    lv_obj_set_style_image_recolor(bat_icon_, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_image_recolor_opa(bat_icon_, LV_OPA_COVER, 0);
    lv_obj_set_pos(bat_icon_, 14, 2);
    bat_label_ = make_label(root_, "--%", 54, 12, 62, &lv_font_qq_cjk_16, 0xffffff);
    lv_obj_set_style_text_align(bat_label_, LV_TEXT_ALIGN_LEFT, 0);

    // Song title starts right below volume row (no status row above it when playing)
    title_label_ = make_label(root_, "", 12, 44, 216, &lv_font_qq_cjk_16, 0xffffff);
    lv_label_set_long_mode(title_label_, LV_LABEL_LONG_WRAP);

    artist_label_ = make_label(root_, "", 12, 66, 216, &lv_font_qq_cjk_16, MUTED);
    lv_label_set_long_mode(artist_label_, LV_LABEL_LONG_DOT);

    time_label_ = make_label(root_, "--:-- / --:--", 10, 88, 220, &lv_font_montserrat_16, MUTED);

    // 2x2 button grid: top-left Play/Pause, top-right Next, bottom-left Mode icon, bottom-right Source cycle
    make_btn(root_, 12, 132, 102, 46, "暂停", &lv_font_qq_cjk_16, BLUE, on_toggle, nullptr, &pause_lbl_);
    make_btn(root_, 126, 132, 102, 46, "下一首", &lv_font_qq_cjk_16, GREEN, on_next, nullptr);
    lv_obj_t *mode_btn = make_btn(root_, 12, 184, 102, 46, nullptr, &lv_font_montserrat_16, PURPLE, on_mode, this);
    mode_img_ = lv_image_create(mode_btn);
    lv_image_set_src(mode_img_, &music_cast_icons::loop);
    lv_obj_center(mode_img_);
    last_source_ = music_cast::snapshot().source;
    make_btn(root_, 126, 184, 102, 46, music_cast::source_label(last_source_), &lv_font_qq_cjk_16, TEAL, on_source_cycle, this, &src_lbl_);

    // Top-right Exit button (same width as grid buttons) + enlarged 120x120 top-right quarter touch area
    make_btn(root_, 126, 6, 102, 34, "退出", &lv_font_qq_cjk_16, ACCENT, on_exit, this);
    lv_obj_t *exit_hit = make_box(root_, 120, 0, 120, 120, BG, 0, true);
    lv_obj_set_style_bg_opa(exit_hit, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(exit_hit, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_add_event_cb(exit_hit, on_exit, LV_EVENT_CLICKED, this);

    // Full-screen QQ QR login overlay (shown only while controller is in kQrLogin state).
    qr_panel_ = make_box(root_, 0, 0, BSP_LCD_H_RES, BSP_LCD_V_RES, BG, 0, true);
    qr_hint_label_ = make_label(qr_panel_, "正在获取二维码", 4, 5, 168, &lv_font_qq_cjk_16, 0xffffff);
    lv_obj_set_style_text_align(qr_hint_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_label_set_long_mode(qr_hint_label_, LV_LABEL_LONG_DOT);
    make_btn(qr_panel_, 176, 2, 60, 24, "退出", &lv_font_qq_cjk_16, ACCENT, on_exit, this);
    constexpr int QR_CANVAS_PX = 210;
    qr_canvas_ = lv_canvas_create(qr_panel_);
    lv_obj_set_pos(qr_canvas_, 15, 28);
    qr_buf_ = static_cast<uint16_t *>(heap_caps_calloc(QR_CANVAS_PX * QR_CANVAS_PX, sizeof(uint16_t), MALLOC_CAP_SPIRAM));
    if (!qr_buf_) qr_buf_ = static_cast<uint16_t *>(heap_caps_calloc(QR_CANVAS_PX * QR_CANVAS_PX, sizeof(uint16_t), MALLOC_CAP_8BIT));
    if (qr_buf_) {
        for (int i = 0; i < QR_CANVAS_PX * QR_CANVAS_PX; ++i) qr_buf_[i] = 0xFFFF;
        lv_canvas_set_buffer(qr_canvas_, qr_buf_, QR_CANVAS_PX, QR_CANVAS_PX, LV_COLOR_FORMAT_RGB565);
    }
    lv_obj_add_flag(qr_panel_, LV_OBJ_FLAG_HIDDEN);

    // Spinner shown in place of the 3 middle rows while waking from standby until WiFi+speaker reconnect.
    spinner_ = lv_spinner_create(root_);
    lv_obj_set_size(spinner_, 64, 64);
    lv_obj_set_pos(spinner_, 88, 48);
    lv_obj_set_style_bg_opa(spinner_, LV_OPA_TRANSP, 0);
    lv_obj_set_style_arc_width(spinner_, 6, LV_PART_MAIN);
    lv_obj_set_style_arc_color(spinner_, lv_color_hex(0x334155), LV_PART_MAIN);
    lv_obj_set_style_arc_width(spinner_, 6, LV_PART_INDICATOR);
    lv_obj_set_style_arc_color(spinner_, lv_color_hex(0x3b82f6), LV_PART_INDICATOR);
    lv_obj_add_flag(spinner_, LV_OBJ_FLAG_HIDDEN);
    last_loading_view_ = false;

    gpio_config_t kcfg = {};
    kcfg.pin_bit_mask = (1ULL << GPIO_NUM_0) | (1ULL << GPIO_NUM_4);
    kcfg.mode = GPIO_MODE_INPUT;
    kcfg.pull_up_en = GPIO_PULLUP_ENABLE;
    gpio_config(&kcfg);

    music_cast::start();
    set_music_cast_pwr_intercept(true);
    timer_ = lv_timer_create(poll, 100, this);
    if (!timer_) { ESP_LOGE("qq_ui", "timer alloc failed"); close(); return false; }
    ESP_LOGI("qq_ui", "run() OK");
    return true;
}

void MusicCastApp::poll(lv_timer_t *t)
{
    auto *self = static_cast<MusicCastApp *>(lv_timer_get_user_data(t));
    if (!self || !self->title_label_) return;
    auto s = music_cast::snapshot();

    // QR login overlay takes over the whole screen; block player key/touch commands underneath.
    bool qr_mode = (s.state == music_cast::State::kQrLogin);
    if (qr_mode && self->qr_panel_) {
        (void)consume_music_pwr_short_press();
        if (lv_obj_has_flag(self->qr_panel_, LV_OBJ_FLAG_HIDDEN)) {
            lv_obj_remove_flag(self->qr_panel_, LV_OBJ_FLAG_HIDDEN);
        }
        constexpr int N = 210;
        if (self->qr_buf_ && s.qr_stage == 1 && self->shown_qr_seq_ != -2) {
            for (int i = 0; i < N * N; ++i) self->qr_buf_[i] = 0xFFFF;
            lv_obj_invalidate(self->qr_canvas_);
            self->shown_qr_seq_ = -2;
        }
        if (self->qr_buf_ && s.qr_n > 0 && s.qr_n <= 53 && s.qr_seq != self->shown_qr_seq_) {
            uint8_t grid[53 * 53];
            if (music_cast::copy_qr_grid(grid, sizeof(grid))) {
                for (int i = 0; i < N * N; ++i) self->qr_buf_[i] = 0xFFFF;
                int n = s.qr_n;
                int scale = N / n;
                int pad = (N - n * scale) / 2;
                for (int r = 0; r < n; ++r) {
                    for (int c = 0; c < n; ++c) {
                        if (!grid[r * n + c]) continue;
                        int x0 = pad + c * scale, y0 = pad + r * scale;
                        for (int dy = 0; dy < scale; ++dy) {
                            uint16_t *row = &self->qr_buf_[(y0 + dy) * N];
                            for (int dx = 0; dx < scale; ++dx) row[x0 + dx] = 0x0000;
                        }
                    }
                }
                lv_obj_invalidate(self->qr_canvas_);
                self->shown_qr_seq_ = s.qr_seq;
            }
        }
        if (self->qr_hint_label_) {
            const char *hint = "正在获取二维码";
            if (s.qr_stage == 2) hint = "请用手机QQ扫码";
            else if (s.qr_stage == 3) hint = "请在手机上确认登录";
            else if (s.qr_stage == 4) hint = "正在登录中";
            if (strcmp(lv_label_get_text(self->qr_hint_label_), hint) != 0) {
                lv_label_set_text(self->qr_hint_label_, hint);
            }
        }
        return;
    }
    if (self->qr_panel_ && !lv_obj_has_flag(self->qr_panel_, LV_OBJ_FLAG_HIDDEN)) {
        lv_obj_add_flag(self->qr_panel_, LV_OBJ_FLAG_HIDDEN);
        self->shown_qr_seq_ = -1;
    }

    // Status shown in title slot only while loading or on error; removed when playing
    bool playing_like = (s.state == music_cast::State::kPlaying || s.state == music_cast::State::kPaused);
    char status[64] = "";
    uint32_t title_color = 0xffffff;
    if (!playing_like) {
        switch (s.state) {
        case music_cast::State::kIdle: std::snprintf(status, sizeof(status), "Stopped"); break;
        case music_cast::State::kConnecting: std::snprintf(status, sizeof(status), "Waiting WiFi..."); break;
        case music_cast::State::kLoading: std::snprintf(status, sizeof(status), "Loading..."); break;
        case music_cast::State::kPushing: std::snprintf(status, sizeof(status), "Pushing..."); break;
        case music_cast::State::kError:
            title_color = ACCENT;
            if (s.error_code == 2) std::snprintf(status, sizeof(status), "Cookie expired?");
            else if (s.error_code == 3) std::snprintf(status, sizeof(status), "Speaker offline");
            else std::snprintf(status, sizeof(status), "WiFi failed");
            break;
        default: break;
        }
    }

    char song_title[160], artist_text[160], time_text[40];
    music_cast::get_now_meta(song_title, sizeof(song_title), artist_text, sizeof(artist_text));
    const char *t_str = status[0] ? status : song_title;

    if (self->title_label_ && strcmp(lv_label_get_text(self->title_label_), t_str) != 0) {
        lv_label_set_text(self->title_label_, t_str);
        lv_obj_set_style_text_color(self->title_label_, lv_color_hex(title_color), 0);
    }

    if (self->artist_label_) {
        if (playing_like && strcmp(lv_label_get_text(self->artist_label_), artist_text) != 0) {
            lv_label_set_text(self->artist_label_, artist_text);
        } else if (!playing_like && lv_label_get_text(self->artist_label_)[0] != '\0') {
            lv_label_set_text(self->artist_label_, "");
        }
    }

    if (s.track_count > 0) {
        std::string p = music_cast::format_mmss(s.pos_sec);
        std::string d = music_cast::format_mmss(s.dur_sec);
        std::snprintf(time_text, sizeof(time_text), "%s / %s", p.c_str(), d.c_str());
    } else {
        std::snprintf(time_text, sizeof(time_text), "--:-- / --:--");
    }
    if (self->time_label_ && strcmp(lv_label_get_text(self->time_label_), time_text) != 0) {
        lv_label_set_text(self->time_label_, time_text);
    }

    bool loading_view = s.resyncing;
    if (loading_view != self->last_loading_view_) {
        self->last_loading_view_ = loading_view;
        if (self->title_label_) {
            if (loading_view) lv_obj_add_flag(self->title_label_, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_remove_flag(self->title_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (self->artist_label_) {
            if (loading_view) lv_obj_add_flag(self->artist_label_, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_remove_flag(self->artist_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (self->time_label_) {
            if (loading_view) lv_obj_add_flag(self->time_label_, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_remove_flag(self->time_label_, LV_OBJ_FLAG_HIDDEN);
        }
        if (self->spinner_) {
            if (loading_view) lv_obj_remove_flag(self->spinner_, LV_OBJ_FLAG_HIDDEN);
            else lv_obj_add_flag(self->spinner_, LV_OBJ_FLAG_HIDDEN);
        }
    }

    // Compact layout: place artist right below actual title bottom, time right below artist bottom (no empty lines)
    lv_obj_update_layout(self->title_label_);
    int y_title = lv_obj_get_y(self->title_label_);
    int h_title = lv_obj_get_height(self->title_label_);
    if (self->artist_label_) {
        int new_ay = y_title + (h_title > 0 ? h_title : 20) + 2;
        if (lv_obj_get_y(self->artist_label_) != new_ay) lv_obj_set_y(self->artist_label_, new_ay);
        lv_obj_update_layout(self->artist_label_);
        int new_ty = lv_obj_get_y(self->artist_label_) + lv_obj_get_height(self->artist_label_) + 2;
        if (self->time_label_ && lv_obj_get_y(self->time_label_) != new_ty) {
            lv_obj_set_y(self->time_label_, new_ty);
        }
    }

    const char *pl = s.state == music_cast::State::kPaused ? "继续" : "暂停";
    if (self->pause_lbl_ && strcmp(lv_label_get_text(self->pause_lbl_), pl) != 0) {
        lv_label_set_text(self->pause_lbl_, pl);
        lv_obj_center(self->pause_lbl_);
    }

    int64_t now_ms = esp_timer_get_time() / 1000;
    if (!self->mode_inited_) {
        self->mode_inited_ = true;
        self->last_random_mode_ = s.random_mode;
    } else if (s.random_mode != self->last_random_mode_) {
        self->last_random_mode_ = s.random_mode;
        self->top_status_ = TopStatus::kMode;
        self->toast_random_ = s.random_mode;
        self->top_status_until_ms_ = now_ms + 2000;
    }
    if (s.source != self->last_source_) {
        self->last_source_ = s.source;
        self->top_status_ = TopStatus::kSource;
        self->top_status_until_ms_ = now_ms + 2000;
    }
    if (self->src_lbl_) {
        const char *want_src = music_cast::source_label(s.source);
        if (strcmp(lv_label_get_text(self->src_lbl_), want_src) != 0) {
            lv_label_set_text(self->src_lbl_, want_src);
            lv_obj_center(self->src_lbl_);
        }
    }

    const lv_image_dsc_t *want_icon = s.random_mode ? &music_cast_icons::shuffle : &music_cast_icons::loop;
    if (self->mode_img_ && lv_image_get_src(self->mode_img_) != want_icon) {
        lv_image_set_src(self->mode_img_, want_icon);
        lv_obj_center(self->mode_img_);
    }

    if (consume_music_pwr_short_press() && !s.resyncing) {
        bool will_pause = (s.state != music_cast::State::kPaused);
        music_cast::toggle_pause();
        self->top_status_ = TopStatus::kPause;
        self->toast_pause_ = will_pause;
        self->top_status_until_ms_ = now_ms + 2000;
    }
    bool boot_down = (gpio_get_level(GPIO_NUM_0) == 0);
    bool plus_down = (gpio_get_level(GPIO_NUM_4) == 0);
    if (!s.resyncing && now_ms - self->last_vol_key_ms_ >= 250) {
        if (plus_down && !self->last_plus_down_) {
            music_cast::change_volume(5);
            self->last_vol_key_ms_ = now_ms;
            self->top_status_ = TopStatus::kVol;
            self->top_status_until_ms_ = now_ms + 2000;
        } else if (boot_down && !self->last_boot_down_) {
            music_cast::change_volume(-5);
            self->last_vol_key_ms_ = now_ms;
            self->top_status_ = TopStatus::kVol;
            self->top_status_until_ms_ = now_ms + 2000;
        }
    }
    self->last_boot_down_ = boot_down;
    self->last_plus_down_ = plus_down;

    bool slot_active = (self->top_status_ != TopStatus::kNone) && (now_ms < self->top_status_until_ms_);
    bool show_bar = slot_active && (self->top_status_ == TopStatus::kVol);
    if (self->vol_bar_) {
        if (show_bar) {
            lv_bar_set_value(self->vol_bar_, s.volume >= 0 ? s.volume : 0, LV_ANIM_OFF);
            lv_obj_remove_flag(self->vol_bar_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(self->vol_bar_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    // Battery % shown top-left by default; hidden while top toast/volume slot is active or within 2s of user actions.
    if (self->bat_label_) {
        bool bat_vis = !slot_active && (now_ms >= self->bat_hide_until_ms_);
        if (bat_vis) {
            if (now_ms >= self->next_bat_read_ms_) {
                self->next_bat_read_ms_ = now_ms + 3000;
                int pct = qq_battery_percent();
                if (pct >= 0) self->last_bat_pct_ = pct;
            }
            char btxt[16];
            if (self->last_bat_pct_ >= 0) std::snprintf(btxt, sizeof(btxt), "%d%%", self->last_bat_pct_);
            else std::snprintf(btxt, sizeof(btxt), "--%%");
            if (strcmp(lv_label_get_text(self->bat_label_), btxt) != 0) lv_label_set_text(self->bat_label_, btxt);
            // Same 5-state icon rule as desktop status bar: charging=4, else (pct-1)/25 -> 0..3.
            int bstate = 3;
            if (self->last_bat_pct_ >= 1) {
                int pc = self->last_bat_pct_ > 100 ? 100 : self->last_bat_pct_;
                bstate = qq_battery_charging() ? 4 : (pc - 1) / 25;
            }
            if (bstate != self->last_bat_state_) {
                self->last_bat_state_ = bstate;
                static const lv_image_dsc_t *icons[5] = {
                    &esp_brookesia_image_large_status_bar_battery_level1_36_36,
                    &esp_brookesia_image_large_status_bar_battery_level2_36_36,
                    &esp_brookesia_image_large_status_bar_battery_level3_36_36,
                    &esp_brookesia_image_large_status_bar_battery_level4_36_36,
                    &esp_brookesia_image_large_status_bar_battery_charge_36_36,
                };
                lv_image_set_src(self->bat_icon_, icons[bstate]);
            }
            if (self->bat_icon_) lv_obj_remove_flag(self->bat_icon_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_remove_flag(self->bat_label_, LV_OBJ_FLAG_HIDDEN);
        } else {
            if (self->bat_icon_) lv_obj_add_flag(self->bat_icon_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_add_flag(self->bat_label_, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (self->status_label_) {
        const char *txt = "";
        if (slot_active && self->top_status_ == TopStatus::kMode) txt = self->toast_random_ ? "随机播放" : "循环播放";
        else if (slot_active && self->top_status_ == TopStatus::kPause) txt = self->toast_pause_ ? "暂停" : "播放";
        else if (slot_active && self->top_status_ == TopStatus::kSource) txt = music_cast::source_label(s.source);
        if (strcmp(lv_label_get_text(self->status_label_), txt) != 0) {
            lv_label_set_text(self->status_label_, txt);
            lv_obj_set_pos(self->status_label_, 2, 11);
        }
    }
}

void MusicCastApp::on_toggle(lv_event_t *)
{
    MusicCastApp::requestInstance()->bat_hide_until_ms_ = esp_timer_get_time() / 1000 + 2000;
    music_cast::toggle_pause();
}
void MusicCastApp::on_next(lv_event_t *)
{
    MusicCastApp::requestInstance()->bat_hide_until_ms_ = esp_timer_get_time() / 1000 + 2000;
    music_cast::next_track();
}

void MusicCastApp::on_exit(lv_event_t *e)
{
    auto *self = static_cast<MusicCastApp *>(lv_event_get_user_data(e));
    music_cast::stop_playback();
    if (self) self->notifyCoreClosed();
}

void MusicCastApp::on_mode(lv_event_t *)
{
    MusicCastApp::requestInstance()->bat_hide_until_ms_ = esp_timer_get_time() / 1000 + 2000;
    music_cast::toggle_play_mode();
}
void MusicCastApp::on_source_cycle(lv_event_t *)
{
    MusicCastApp::requestInstance()->bat_hide_until_ms_ = esp_timer_get_time() / 1000 + 2000;
    music_cast::cycle_source();
}

bool MusicCastApp::back()
{
    set_music_cast_pwr_intercept(false);
    music_cast::stop();
    return true;
}

bool MusicCastApp::pause()
{
    set_music_cast_pwr_intercept(false);
    if (timer_) lv_timer_pause(timer_);
    return true;
}

bool MusicCastApp::resume()
{
    set_music_cast_pwr_intercept(true);
    if (timer_) { lv_timer_resume(timer_); lv_timer_reset(timer_); }
    return true;
}

bool MusicCastApp::close()
{
    ESP_LOGI("qq_ui", "close() called");
    set_music_cast_pwr_intercept(false);
    music_cast::stop_playback();
    if (timer_) { lv_timer_delete(timer_); timer_ = nullptr; }
    if (root_) { lv_obj_delete(root_); root_ = nullptr; }
    if (qr_buf_) { heap_caps_free(qr_buf_); qr_buf_ = nullptr; }
    qr_panel_ = qr_canvas_ = qr_hint_label_ = spinner_ = bat_label_ = bat_icon_ = nullptr;
    last_bat_pct_ = -1; next_bat_read_ms_ = 0; bat_hide_until_ms_ = 0; last_bat_state_ = -1;
    last_loading_view_ = false;
    shown_qr_seq_ = -1;
    title_label_ = artist_label_ = time_label_ = status_label_ = vol_bar_ = nullptr;
    pause_btn_ = pause_lbl_ = nullptr;
    src_lbl_ = nullptr;
    mode_img_ = nullptr;
    mode_inited_ = false;
    last_random_mode_ = false;
    top_status_ = TopStatus::kNone;
    top_status_until_ms_ = 0;
    return true;
}

} // namespace esp_brookesia::apps
