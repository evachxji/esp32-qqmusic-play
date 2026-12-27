#pragma once
#include "systems/phone/esp_brookesia_phone_app.hpp"
#include "lvgl.h"

namespace esp_brookesia::apps {

class UsbMscApp : public systems::phone::App {
public:
    static UsbMscApp *requestInstance();
    ~UsbMscApp() override;

protected:
    bool init() override { return true; }
    bool run() override;
    bool back() override;
    bool close() override;
    bool deinit() override { return close(); }
    bool pause() override;
    bool resume() override { return true; }

private:
    UsbMscApp();
    static UsbMscApp *instance_;
    static void start_task(void *);
    static void poll(lv_timer_t *);
    static void on_exit(lv_event_t *);
    void request_safe_exit();

    lv_obj_t *status_label_ = nullptr;
    lv_obj_t *exit_btn_ = nullptr;
    lv_timer_t *timer_ = nullptr;
};
}
