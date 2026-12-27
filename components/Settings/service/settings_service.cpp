#include "app_support.hpp"
#include "settings_service.h"
#include <algorithm>
#include <cstdio>
#include <cstring>
#include "esp_app_desc.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_mac.h"
#include "esp_psram.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

namespace {
portMUX_TYPE mutex = portMUX_INITIALIZER_UNLOCKED;
TaskHandle_t worker_handle;
settings_snapshot_t state = {};
bool scan_requested;
constexpr unsigned MAX_AP = 24;
settings_ap_t networks[MAX_AP];

void worker(void *)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        CardInfo info = {};
        esp_err_t ret = sd_status;
        if (ret == ESP_OK) {
            auto *card = bsp_sdcard_get_handle();
            info.capacity_bytes = uint64_t(card->csd.capacity) * card->csd.sector_size;
            ret = esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &info.total_bytes, &info.free_bytes);
            info.mounted = ret == ESP_OK;
        }
        portENTER_CRITICAL(&mutex);
        state.sd = info;
        state.sd_error = ret;
        state.sd_busy = false;
        portEXIT_CRITICAL(&mutex);
    }
}
}

bool settings_service_start()
{
    if (worker_handle) return true;
    state.brightness = bsp_display_brightness_get();
    state.volume = playback_volume.load();
    uint8_t mac[6] = {};
    uint32_t flash = 0;
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    esp_flash_get_size(nullptr, &flash);
    std::snprintf(state.mac, sizeof(state.mac), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    std::snprintf(state.firmware, sizeof(state.firmware), "%s", esp_app_get_description()->version);
    std::snprintf(state.sdk, sizeof(state.sdk), "%s", esp_get_idf_version());
    state.flash_mb = flash / (1024 * 1024);
    state.psram_mb = esp_psram_get_size() / (1024 * 1024);
    return xTaskCreate(worker, "settings", 4096, nullptr, 2, &worker_handle) == pdPASS;
}

void settings_service_snapshot(settings_snapshot_t *out, uint16_t first)
{
    if (!out) return;
    portENTER_CRITICAL(&mutex);
    *out = state;
    out->scan_page_count = first < state.scan_count ? std::min<unsigned>(SETTINGS_SCAN_PAGE_SIZE, state.scan_count-first) : 0;
    for(unsigned i=0; i<out->scan_page_count; ++i) out->networks[i]=networks[first+i];
    portEXIT_CRITICAL(&mutex);
}

void settings_service_set_brightness(int percent)
{
    portENTER_CRITICAL(&mutex);
    state.brightness = std::clamp(percent, 10, 100);
    state.controls_pending = true;
    portEXIT_CRITICAL(&mutex);
}

void settings_service_set_volume(int percent)
{
    portENTER_CRITICAL(&mutex);
    state.volume = std::clamp(percent, 0, 100);
    playback_volume = state.volume;
    portEXIT_CRITICAL(&mutex);
}

bool settings_service_scan()
{
    portENTER_CRITICAL(&mutex);
    bool accepted = !state.scan_busy;
    if (accepted) scan_requested = state.scan_busy = true;
    portEXIT_CRITICAL(&mutex);
    return accepted;
}

static void finish_scan(esp_err_t err, uint16_t count = 0)
{
    portENTER_CRITICAL(&mutex);
    state.scan_busy = false;
    state.scan_error = err;
    state.scan_count = count;
    portEXIT_CRITICAL(&mutex);
}

void settings_cancel_scan()
{
    portENTER_CRITICAL(&mutex);
    bool busy = state.scan_busy;
    scan_requested = false;
    portEXIT_CRITICAL(&mutex);
    if (busy) {
        esp_wifi_scan_stop();
        esp_wifi_clear_ap_list();
        finish_scan(ESP_ERR_INVALID_STATE);
    }
}

void settings_service_poll(bool scan_done)
{
    portENTER_CRITICAL(&mutex);
    bool scan = scan_requested, busy = state.scan_busy;
    scan_requested = false;
    if (scan) state.scan_count = 0;
    int brightness = state.controls_pending ? state.brightness : 0;
    portEXIT_CRITICAL(&mutex);
    if (brightness) {
        auto err = bsp_display_brightness_set(brightness);
        portENTER_CRITICAL(&mutex);
        if (state.brightness == brightness) state.controls_pending = false;
        state.controls_error = err;
        portEXIT_CRITICAL(&mutex);
    }
    if (scan) {
        auto err = esp_wifi_scan_start(nullptr, false);
        if (err != ESP_OK) finish_scan(err);
    } else if (scan_done && busy) {
        static wifi_ap_record_t records[MAX_AP];
        uint16_t count = MAX_AP;
        auto err = esp_wifi_scan_get_ap_records(&count, records);
        if (err != ESP_OK) { esp_wifi_clear_ap_list(); finish_scan(err); return; }
        for (unsigned i=0; i<count; ++i) {
            const auto &ap = records[i];
            auto &net = networks[i];
            std::snprintf(net.ssid, sizeof(net.ssid), "%.32s", ap.ssid);
            std::strcpy(net.security, ap.authmode == WIFI_AUTH_OPEN ? "Open" : "Secured");
            net.rssi = ap.rssi; net.channel = ap.primary;
        }
        finish_scan(ESP_OK, count);
    }
}

bool settings_service_check_sd()
{
    if (!worker_handle) return false;
    portENTER_CRITICAL(&mutex);
    bool accepted = !state.sd_busy;
    if (accepted) { state.sd_busy = true; }
    portEXIT_CRITICAL(&mutex);
    if (accepted) xTaskNotifyGive(worker_handle);
    return accepted;
}
