#include "usb_msc_app.hpp"
#include "usb_msc_ctrl.hpp"

#include <cstdio>
#include <cstring>

#include "bsp/esp-bsp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"


namespace {
constexpr uint32_t BG = 0x141c28, ACCENT = 0xd84343, MUTED = 0x9fb0c7;

lv_obj_t *make_label(lv_obj_t *parent, const char *text, int x, int y, int w, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_width(l, w);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, text);
    return l;
}
} // namespace

namespace esp_brookesia::apps {

UsbMscApp *UsbMscApp::instance_ = nullptr;
UsbMscApp *UsbMscApp::requestInstance()
{
    if (!instance_) instance_ = new UsbMscApp();
    return instance_;
}
UsbMscApp::UsbMscApp() : App("USB MSC", nullptr, true, false, false) {}
UsbMscApp::~UsbMscApp() { instance_ = nullptr; }

bool UsbMscApp::run()
{
    lv_obj_t *root = lv_obj_create(lv_screen_active());
    lv_obj_set_pos(root, 0, 0);
    lv_obj_set_size(root, BSP_LCD_H_RES, BSP_LCD_V_RES);
    lv_obj_set_style_bg_color(root, lv_color_hex(BG), 0);
    lv_obj_set_style_radius(root, 0, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_remove_flag(root, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(root, "USB File Transfer", 14, 22, 212, &lv_font_montserrat_20, 0xffffff);
    lv_obj_set_style_text_align(title, LV_TEXT_ALIGN_CENTER, 0);

    status_label_ = make_label(root, "Starting USB mode...", 12, 82, 216, &lv_font_montserrat_16, MUTED);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);

    exit_btn_ = lv_button_create(root);
    lv_obj_set_pos(exit_btn_, 20, 184);
    lv_obj_set_size(exit_btn_, 200, 44);
    lv_obj_set_style_bg_color(exit_btn_, lv_color_hex(ACCENT), 0);
    lv_obj_set_style_radius(exit_btn_, 12, 0);
    lv_obj_add_event_cb(exit_btn_, on_exit, LV_EVENT_CLICKED, this);
    lv_obj_t *btn_lbl = make_label(exit_btn_, "Exit to Desktop", 0, 0, 190, &lv_font_montserrat_16, 0xffffff);
    lv_obj_set_style_text_align(btn_lbl, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_center(btn_lbl);

    timer_ = lv_timer_create(poll, 250, this);
    if (!timer_) { close(); return false; }
    if (xTaskCreate(start_task, "usb_msc_start", 8192, nullptr, 3, nullptr) != pdPASS) {
        close();
        return false;
    }
    return true;
}

void UsbMscApp::start_task(void *)
{
    usb_msc::start();
    vTaskDelete(nullptr);
}

void UsbMscApp::poll(lv_timer_t *t)
{
    auto *self = static_cast<UsbMscApp *>(lv_timer_get_user_data(t));
    if (!self || !self->status_label_) return;
    char text[128] = {};
    switch (usb_msc::state()) {
    case usb_msc::State::kIdle:
    case usb_msc::State::kStarting:
        snprintf(text, sizeof(text), "Switching TF card to USB...\nDo not remove the card.");
        break;
    case usb_msc::State::kActive:
        snprintf(text, sizeof(text), "USB drive is ready on PC.\nEject drive on PC first,\nthen tap Exit or press PWR.");
        break;
    case usb_msc::State::kError:
        snprintf(text, sizeof(text), "Cannot open TF card (0x%x).\nCheck FAT32 card, then Exit.", usb_msc::error_code());
        break;
    case usb_msc::State::kExiting:
        snprintf(text, sizeof(text), "Disconnecting USB...\nReturning to desktop.");
        break;
    }
    if (strcmp(lv_label_get_text(self->status_label_), text) != 0) {
        lv_label_set_text(self->status_label_, text);
    }
}

void UsbMscApp::on_exit(lv_event_t *e)
{
    auto *self = static_cast<UsbMscApp *>(lv_event_get_user_data(e));
    if (self) self->request_safe_exit();
}

void UsbMscApp::request_safe_exit()
{
    if (exit_btn_) lv_obj_add_state(exit_btn_, LV_STATE_DISABLED);
    usb_msc::request_exit();
}

bool UsbMscApp::back()
{
    request_safe_exit();
    return true;
}

bool UsbMscApp::pause()
{
    request_safe_exit();
    return true;
}

bool UsbMscApp::close()
{
    if (usb_msc::state() != usb_msc::State::kIdle) usb_msc::request_exit();
    if (timer_) { lv_timer_delete(timer_); timer_ = nullptr; }
    return true;
}

} // namespace esp_brookesia::apps
