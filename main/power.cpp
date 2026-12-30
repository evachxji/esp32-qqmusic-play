#include "power.hpp"
#include "power_policy.hpp"
#include "usb_msc_ctrl.hpp"
#include "music_cast_ctrl.hpp"
#include "app_support.hpp"
#include "esp_lv_adapter.h"
#include "settings_service.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "esp_sleep.h"
#include "driver/rtc_io.h"
#include "esp_wifi.h"
#include "esp_netif_sntp.h"
#include "nvs_flash.h"

namespace {
constexpr char TAG[] = "desktop_power";
constexpr gpio_num_t PWR = GPIO_NUM_5, PLUS = GPIO_NUM_4, BOOT = GPIO_NUM_0;
std::atomic<bool> touched{false}, online{false}, disconnected{false}, scan_done{false};
std::atomic<bool> music_pwr_intercept{false}, music_pwr_short{false};
std::atomic<bool> boot_open_qq{false};
lv_indev_t *touch_dev = nullptr;
bool saved_ap = false, radio_ready = false, running = false;
int64_t retry_at = 0;
int64_t now_ms() { return esp_timer_get_time() / 1000; }

// This board's IDF 5.5 station records. Never initialize an empty namespace,
// repair/erase the partition, or let Wi-Fi persist runtime configuration.
esp_err_t load_station(wifi_config_t &cfg)
{
    auto *partition = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, "nvs");
    if (!partition) return ESP_ERR_NOT_FOUND;
    static esp_partition_t readonly = *partition;
    readonly.readonly = true;
    ESP_RETURN_ON_ERROR(nvs_flash_init_partition_ptr(&readonly), TAG, "Read-only NVS");
    nvs_handle_t handle;
    ESP_RETURN_ON_ERROR(nvs_open("nvs.net80211", NVS_READONLY, &handle), TAG, "Station namespace");
    struct { uint32_t length; uint8_t data[32]; } ssid = {};
    uint8_t password[65] = {};
    size_t n = sizeof(ssid), m = sizeof(password);
    auto err = nvs_get_blob(handle, "sta.ssid", &ssid, &n);
    if (err == ESP_OK) err = nvs_get_blob(handle, "sta.pswd", password, &m);
    nvs_close(handle);
    if (err != ESP_OK) return err;
    if (n != sizeof(ssid) || !ssid.length || ssid.length > sizeof(ssid.data) || m != sizeof(password))
        return ESP_ERR_INVALID_SIZE;
    memcpy(cfg.sta.ssid, ssid.data, ssid.length);
    memcpy(cfg.sta.password, password, sizeof(cfg.sta.password));
    return ESP_OK;
}

void net_event(void *, esp_event_base_t base, int32_t id, void *)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        online = true;
        ESP_LOGI(TAG, "WiFi got IP");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        online = false;
        disconnected = true;
        ESP_LOGI(TAG, "WiFi disconnected");
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        scan_done = true;
    }
}

esp_err_t init_wifi()
{
    wifi_config_t station = {};
    esp_err_t saved = load_station(station);
    ESP_LOGI(TAG, "Saved station: %s", esp_err_to_name(saved));
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    if (!esp_netif_create_default_wifi_sta()) return ESP_ERR_NO_MEM;
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    cfg.nvs_enable = 0;
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "WiFi init");
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "WiFi RAM");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "STA mode");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, net_event, nullptr), TAG, "WiFi events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, net_event, nullptr), TAG, "IP events");
    if (saved == ESP_OK) {
        auto err = esp_wifi_set_config(WIFI_IF_STA, &station);
        saved_ap = err == ESP_OK;
        if (!saved_ap) ESP_LOGW(TAG, "Station config: %s", esp_err_to_name(err));
    }
    setenv("TZ", "CST-8", 1);
    tzset();
    esp_sntp_config_t time_cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_netif_sntp_init(&time_cfg));
    return ESP_OK;
}

// Only this task starts, stops, scans or connects. Event callbacks only set flags.
void service_wifi()
{
    if (!radio_ready) return;
    if (disconnected.exchange(false) && running) retry_at = now_ms() + 5000;
    if (retry_at > now_ms()) return;
    if (!running) {
        esp_err_t err = esp_wifi_start();
        ESP_LOGI(TAG, "WiFi start: %s", esp_err_to_name(err));
        if (err != ESP_OK) { retry_at = now_ms() + 5000; return; }
        running = true;
        online = false;
    } else if (!retry_at) return;
    retry_at = 0;
    if (saved_ap && !online.load()) {
        esp_err_t err = esp_wifi_connect();
        ESP_LOGI(TAG, "WiFi connect request: %s", esp_err_to_name(err));
        if (err != ESP_OK) retry_at = now_ms() + 5000;
    }
}

// Called without the LVGL lock; LVGL must be running (not paused) or safely parked.
bool set_touch_enabled(bool enabled)
{
    if (bsp_display_lock(1000) != ESP_OK) {
        ESP_LOGE(TAG, "LVGL lock failed for touch toggle");
        return false;
    }
    if (touch_dev) {
        lv_indev_enable(touch_dev, enabled);
        lv_indev_reset(touch_dev, nullptr);
    }
    bsp_display_unlock();
    return true;
}

bool enter_standby(int *saved_brightness)
{
    const int brightness = bsp_display_brightness_get();
    if (brightness <= 0) {
        ESP_LOGE(TAG, "Backlight off failed");
        return false;
    }
    if (esp_lv_adapter_pause(1000) != ESP_OK) {
        ESP_LOGE(TAG, "LVGL pause failed, abort standby");
        return false;
    }
    if (!set_touch_enabled(false)) {
        esp_lv_adapter_resume();
        return false;
    }
    if (bsp_display_backlight_off() != ESP_OK) {
        ESP_LOGE(TAG, "Backlight off failed");
        esp_lv_adapter_resume();
        set_touch_enabled(true);
        return false;
    }
    settings_cancel_scan();
    if (running) {
        auto err = esp_wifi_stop();
        ESP_LOGI(TAG, "WiFi stop: %s", esp_err_to_name(err));
        if (err != ESP_OK && err != ESP_ERR_WIFI_NOT_STARTED) {
            esp_lv_adapter_resume();
            set_touch_enabled(true);
            ESP_ERROR_CHECK_WITHOUT_ABORT(bsp_display_brightness_set(brightness));
            ESP_LOGE(TAG, "Standby cancelled: radio not stopped");
            return false;
        }
        running = false;
    }
    online = false;
    /* Backlight + WiFi + LVGL worker + touch input all suspended until PWR/BOOT wake. */
    *saved_brightness = brightness;
    ESP_LOGI(TAG, "Standby on: screen dark, LVGL paused, touch off, WiFi off");
    return true;
}

void exit_standby(int saved_brightness)
{
    esp_lv_adapter_resume();
    set_touch_enabled(true);
    ESP_ERROR_CHECK_WITHOUT_ABORT(bsp_display_brightness_set(saved_brightness));
    ESP_LOGI(TAG, "Standby off: brightness=%d%%", bsp_display_brightness_get());
    disconnected = scan_done = false;
    retry_at = 0;
    service_wifi();
}

void enter_power_off()
{
    bsp_display_backlight_off();
    settings_cancel_scan();
    if (running) {
        auto err = esp_wifi_stop();
        ESP_LOGI(TAG, "Power off WiFi stop: %s", esp_err_to_name(err));
        running = false;
    }
    online = false;
    // Release battery self-lock: on battery-only power this physically cuts board power.
    gpio_hold_dis(GPIO_NUM_2);
    gpio_config_t out = {};
    out.mode = GPIO_MODE_OUTPUT;
    out.pin_bit_mask = 1ULL << GPIO_NUM_2;
    gpio_config(&out);
    gpio_set_level(GPIO_NUM_2, 0);

    // Wait for PWR release so level-triggered low wakeup cannot fire immediately.
    int64_t t0 = now_ms();
    while (gpio_get_level(PWR) == 0 && now_ms() - t0 < 8000) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    vTaskDelay(pdMS_TO_TICKS(150));

    // On USB power, USB 5V still supplies the chip, so enter deep sleep. Pressing PWR cold-boots from ROM.
    rtc_gpio_init(PWR);
    rtc_gpio_set_direction(PWR, RTC_GPIO_MODE_INPUT_ONLY);
    rtc_gpio_pullup_en(PWR);
    rtc_gpio_pulldown_dis(PWR);
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_sleep_enable_ext0_wakeup(PWR, 0));
    ESP_LOGW(TAG, "Power off: GPIO2=0 battery latch released, entering deep sleep until PWR press");
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_deep_sleep_start();
}

void power_task(void *)
{
    auto err = init_wifi();
    radio_ready = err == ESP_OK;
    if (!radio_ready) ESP_LOGE(TAG, "WiFi unavailable: %s", esp_err_to_name(err));
    PowerPolicy policy;
    bool standby = false, boot_held = false;
    int standby_brightness = 100, last_boot = -100;
    for (;;) {
        const auto now = now_ms();
        bool boot = !gpio_get_level(BOOT);
        bool boot_edge = (boot && !boot_held);
        if (boot && !boot_held && now - last_boot >= 80) { ++boot_presses; last_boot = now; }
        boot_held = boot;
        bool active = touched.exchange(false) || boot || !gpio_get_level(PLUS);
        bool qr_busy = (music_cast::snapshot().state == music_cast::State::kQrLogin);
        auto action = policy.sample(now, !gpio_get_level(PWR), active || qr_busy);
        if (usb_msc::state() != usb_msc::State::kIdle) {
            if (action == PowerPolicy::Action::button || action == PowerPolicy::Action::shutdown) {
                usb_msc::request_exit();
            }
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }
        if (action == PowerPolicy::Action::shutdown) {
            ESP_LOGI(TAG, "PWR long press 3s -> shutdown");
            enter_power_off(); // does not return: deep sleep / battery latch off
        }
        if (standby) {
            if (boot_edge) {
                exit_standby(standby_brightness);
                standby = false;
                boot_open_qq.store(true);
                ESP_LOGI(TAG, "BOOT pressed in standby -> wake screen and request QQ Fav");
            } else if (action == PowerPolicy::Action::button) {
                exit_standby(standby_brightness);
                standby = false;
                policy.woke(now_ms());
            }
        } else {
            if (boot_edge) boot_open_qq.store(true);
            if (action == PowerPolicy::Action::button && music_pwr_intercept.load()) {
                ESP_LOGI(TAG, "Music PWR short press -> play/pause toggle (stay awake)");
                music_pwr_short.store(true);
                policy.woke(now_ms());
            } else if (action == PowerPolicy::Action::button || action == PowerPolicy::Action::idle) {
                ESP_LOGI(TAG, "Enter: %s", action == PowerPolicy::Action::idle ? "idle 10s" : "PWR");
                if (enter_standby(&standby_brightness)) standby = true;
                policy.woke(now_ms());
            } else {
                service_wifi();
                settings_service_poll(scan_done.exchange(false));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
} // namespace

bool wifi_connected() { return online.load(); }

void set_music_cast_pwr_intercept(bool enabled)
{
    if (enabled) music_pwr_short.store(false);
    music_pwr_intercept.store(enabled);
}

bool consume_music_pwr_short_press()
{
    return music_pwr_short.exchange(false);
}

bool consume_boot_open_qq()
{
    return boot_open_qq.exchange(false);
}

// Registered while app_main holds the LVGL lock. The GUI only publishes activity.
void watch_touch(lv_indev_t *touch)
{
    touch_dev = touch;
    lv_indev_add_event_cb(touch, [](lv_event_t *e) {
        auto code = lv_event_get_code(e);
        if (code == LV_EVENT_PRESSED || code == LV_EVENT_RELEASED) touched = true;
        if (code == LV_EVENT_PRESSED) {
            lv_point_t p = {};
            auto *tp = static_cast<lv_indev_t *>(lv_event_get_user_data(e));
            if (tp) {
                lv_indev_get_point(tp, &p);
                ESP_LOGI("touch_dbg", "touch PRESSED x=%ld y=%ld", (long)p.x, (long)p.y);
            }
        }
    }, LV_EVENT_ALL, touch);
    lv_timer_create([](lv_timer_t *timer) {
        auto *tp = static_cast<lv_indev_t *>(lv_timer_get_user_data(timer));
        if (lv_indev_get_state(tp) == LV_INDEV_STATE_PRESSED) touched = true;
    }, 50, touch);
}

void start_power_task()
{
    gpio_config_t input = {};
    input.mode = GPIO_MODE_INPUT;
    input.pin_bit_mask = (1ULL << PWR) | (1ULL << PLUS) | (1ULL << BOOT);
    input.pull_up_en = GPIO_PULLUP_ENABLE;
    rtc_gpio_deinit(PWR); // restore RTC IO pad to digital GPIO after deep-sleep wakeup
    ESP_ERROR_CHECK(gpio_config(&input));
    ESP_ERROR_CHECK(xTaskCreate(power_task, "desktop_power", 8192, nullptr, 4, nullptr) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
