/*
 * SPDX-FileCopyrightText: 2023-2025 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: CC0-1.0
 */
#include "power.hpp"
#include "Settings.hpp"
#include "settings_service.h"
#include "Photos.hpp"
#include "Qmi8658Ball.hpp"
#include "Music.hpp"
#include "usb_msc_app.hpp"
#include "music_cast_app.hpp"
#include "bsp/esp-bsp.h"
#include "esp_brookesia.hpp"

#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "Main"
#include "esp_lib_utils.h"

#include "./dark/stylesheet.hpp"

#include "esp_brookesia_app_squareline_demo.hpp"

#include "driver/gpio.h"
#include "esp_system.h"

using namespace esp_brookesia;
using namespace esp_brookesia::gui;
using namespace esp_brookesia::systems::phone;
using namespace esp_brookesia::apps;

#define TAG   "main"

static void power_init(void)
{
    gpio_config_t io_conf = {};
    io_conf.intr_type = GPIO_INTR_DISABLE;
    io_conf.mode = GPIO_MODE_OUTPUT;
    io_conf.pin_bit_mask = (1ULL << GPIO_NUM_2);
    io_conf.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
    ESP_ERROR_CHECK(gpio_config(&io_conf));
    /*power on*/
    ESP_ERROR_CHECK(gpio_set_level(GPIO_NUM_2, 1));
    ESP_ERROR_CHECK(gpio_hold_en(GPIO_NUM_2));
}

extern "C" void app_main(void)
{
    power_init();
    ESP_LOGI(TAG, "Reset reason: %d", esp_reset_reason());

    lv_display_t *disp = bsp_display_start();
    lv_indev_t *tp = bsp_display_get_input_dev();
    if (!disp || !tp) { ESP_LOGE(TAG, "Display or touch unavailable"); return; }
    ESP_ERROR_CHECK(bsp_display_backlight_on());
    sd_status = bsp_sdcard_mount();
    ESP_LOGI(TAG, "TF mount: %s", esp_err_to_name(sd_status));
    if (!settings_service_start()) ESP_LOGE(TAG, "Settings worker unavailable");
    /* Configure GUI lock */
    LvLock::registerCallbacks([](int timeout_ms) {
        esp_err_t ret = bsp_display_lock(timeout_ms);
        ESP_UTILS_CHECK_FALSE_RETURN(ret == ESP_OK, false, "Lock failed (timeout_ms: %d)", timeout_ms);

        return true;
    }, []() {
        bsp_display_unlock();
        return true;
    });

    {
        LvLockGuard gui_guard;
        /* Create a phone object */
        ESP_LOGI(TAG, "Create phone object");
        systems::phone::Phone *phone = new systems::phone::Phone(disp);
        ESP_UTILS_CHECK_FALSE_EXIT(phone->setTouchDevice(tp), "Touch registration failed");
        watch_touch(tp);

        Stylesheet *stylesheet = new systems::phone::Stylesheet(STYLESHEET_240_240_DARK);
        ESP_UTILS_CHECK_NULL_EXIT(stylesheet, "Create stylesheet failed");

        ESP_UTILS_LOGI("Using stylesheet (%s)", stylesheet->core.name);
        ESP_UTILS_CHECK_FALSE_EXIT(phone->addStylesheet(stylesheet), "Add stylesheet failed");
        ESP_UTILS_CHECK_FALSE_EXIT(phone->activateStylesheet(stylesheet), "Activate stylesheet failed");
        delete stylesheet;

        /* Begin the phone */
        ESP_UTILS_CHECK_FALSE_EXIT(phone->begin(), "Begin failed");
        // assert(phone->getDisplay().showContainerBorder() && "Show container border failed");

        /* Init and install apps from registry */
        std::vector<systems::base::Manager::RegistryAppInfo> inited_apps;
        ESP_UTILS_CHECK_FALSE_EXIT(phone->initAppFromRegistry(inited_apps), "Init app registry failed");
        ESP_UTILS_CHECK_FALSE_EXIT(phone->installAppFromRegistry(inited_apps), "Install app registry failed");

        App *apps[] = {Settings::requestInstance(), MusicCastApp::requestInstance(), Music::requestInstance(),
                       SquarelineDemo::requestInstance(), Photos::requestInstance(), Qmi8658Ball::requestInstance(),
                       UsbMscApp::requestInstance()};
        for (auto *app : apps) {
            const int id = app ? phone->installApp(app) : -1;
            ESP_UTILS_CHECK_FALSE_EXIT(id >= 0, "App install failed");
            ESP_LOGI(TAG, "Installed %s id=%d", app->getName(), id);
        }

        /* Create a timer to update the clock */
        lv_timer_create([](lv_timer_t *t) {
            time_t now;
            struct tm timeinfo;
            Phone *phone = static_cast<Phone *>(lv_timer_get_user_data(t));

            ESP_UTILS_CHECK_NULL_EXIT(phone, "Invalid phone");

            time(&now);
            localtime_r(&now, &timeinfo);

            ESP_UTILS_CHECK_FALSE_EXIT(
                phone->getDisplay().getStatusBar()->setClock(timeinfo.tm_hour, timeinfo.tm_min),
                "Refresh status bar failed"
            );

            phone->getDisplay().getStatusBar()->setWifiIconState(wifi_connected() ? 2 : 0);
            auto *recents = phone->getDisplay().getRecentsScreen();
            if (recents) recents->setMemoryLabel(
                heap_caps_get_free_size(MALLOC_CAP_INTERNAL)/1024, heap_caps_get_total_size(MALLOC_CAP_INTERNAL)/1024,
                heap_caps_get_free_size(MALLOC_CAP_SPIRAM)/1024, heap_caps_get_total_size(MALLOC_CAP_SPIRAM)/1024);
        }, 1000, phone);

        /* BOOT shortcut on desktop: open QQ Fav (screen wake is handled by power task). */
        lv_timer_create([](lv_timer_t *t) {
            auto *phone = static_cast<Phone *>(lv_timer_get_user_data(t));
            if (!consume_boot_open_qq()) return;
            if (phone && !phone->getManager().getActiveApp()) {
                ESP_LOGI(TAG, "BOOT on desktop -> start QQ Fav (id=%d)", MusicCastApp::requestInstance()->getId());
                systems::base::Context::AppEventData ev = {
                    .id = MusicCastApp::requestInstance()->getId(),
                    .type = systems::base::Context::AppEventType::START,
                    .data = nullptr,
                };
                phone->sendAppEvent(&ev);
            }
        }, 100, phone);
    }
    start_power_task();
}
