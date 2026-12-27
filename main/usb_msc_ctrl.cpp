#include "usb_msc_ctrl.hpp"

#include <atomic>
#include <cstdlib>

#include "bsp/esp-bsp.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "tusb.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef DESKTOP_POWER_HOST_TEST
void test_set_force_factory(void);
#endif

namespace {
constexpr char TAG[] = "usb_msc";
std::atomic<usb_msc::State> state_{usb_msc::State::kIdle};
std::atomic<int> error_{0};
std::atomic<bool> exit_queued_{false};
bool tusb_installed_ = false;

static bool fail(int err)
{
    error_ = err;
    state_ = usb_msc::State::kError;
    ESP_LOGE(TAG, "USB MSC start failed: 0x%x", err);
    return false;
}

static void set_force_factory_boot(void)
{
#ifdef DESKTOP_POWER_HOST_TEST
    test_set_force_factory();
#else
    /* Bootloader one-shot RTC flag: boots factory directly, skipping USB chooser. */
    volatile unsigned *w = (volatile unsigned *)0x50001800U;
    w[0] = 0x55424631U;
    w[1] = 0xFAU;
    w[2] = 0x55424631U ^ 0xFAU ^ 0xA5A5A5A5U;
#endif
}

static void exit_task(void *)
{
    usb_msc::exit_and_reboot();
    vTaskDelete(nullptr);
}
} // namespace

namespace usb_msc {

State state() { return state_.load(); }
int error_code() { return error_.load(); }
bool is_active() { return state_.load() == State::kActive; }

bool start()
{
    if (state_.load() != State::kIdle) return state_.load() == State::kActive;
    state_ = State::kStarting;
    error_ = 0;

    /* Never expose FAT blocks to PC while ESP side still has FATFS mounted. */
    if (bsp_sdcard_get_handle() != nullptr && bsp_sdcard_unmount() != ESP_OK) {
        return fail(ESP_FAIL);
    }

    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot_cfg = {};
    slot_cfg.width = 1;
    slot_cfg.clk = GPIO_NUM_16;
    slot_cfg.cmd = GPIO_NUM_15;
    slot_cfg.d0 = GPIO_NUM_17;
    slot_cfg.d1 = slot_cfg.d2 = slot_cfg.d3 = GPIO_NUM_NC;
    slot_cfg.d4 = slot_cfg.d5 = slot_cfg.d6 = slot_cfg.d7 = GPIO_NUM_NC;
    slot_cfg.cd = SDMMC_SLOT_NO_CD;
    slot_cfg.wp = SDMMC_SLOT_NO_WP;
    slot_cfg.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    int err = (*host.init)();
    if (err != ESP_OK) return fail(err);
    if (sdmmc_host_init_slot(host.slot, &slot_cfg) != ESP_OK) return fail(ESP_FAIL);

    sdmmc_card_t *card = static_cast<sdmmc_card_t *>(calloc(1, sizeof(sdmmc_card_t)));
    if (!card) return fail(ESP_ERR_NO_MEM);
    err = sdmmc_card_init(&host, card);
    if (err == ESP_ERR_TIMEOUT) {
        /* Warm-reset SD card sometimes misses first OCR; one bounded retry. */
        vTaskDelay(pdMS_TO_TICKS(200));
        err = sdmmc_card_init(&host, card);
    }
    if (err != ESP_OK) return fail(err);

    tinyusb_msc_storage_config_t storage_cfg = {};
    storage_cfg.mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB;
    storage_cfg.fat_fs.base_path = nullptr;
    storage_cfg.fat_fs.config.format_if_mount_failed = false;
    storage_cfg.fat_fs.config.max_files = 5;
    storage_cfg.fat_fs.format_flags = 0;
    storage_cfg.fat_fs.do_not_format = true;
    storage_cfg.medium.card = card;

    tinyusb_msc_storage_handle_t msc_hdl = nullptr;
    err = tinyusb_msc_new_storage_sdmmc(&storage_cfg, &msc_hdl);
    if (err != ESP_OK) return fail(err);

    static const tusb_desc_device_t dev_desc = {
        .bLength = sizeof(tusb_desc_device_t),
        .bDescriptorType = TUSB_DESC_DEVICE,
        .bcdUSB = 0x0200,
        .bDeviceClass = TUSB_CLASS_MISC,
        .bDeviceSubClass = MISC_SUBCLASS_COMMON,
        .bDeviceProtocol = MISC_PROTOCOL_IAD,
        .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
        .idVendor = 0x303A,
        .idProduct = 0x4002,
        .bcdDevice = 0x200,
        .iManufacturer = 0x01,
        .iProduct = 0x02,
        .iSerialNumber = 0x03,
        .bNumConfigurations = 0x01
    };
    static const uint8_t cfg_desc[] = {
        TUD_CONFIG_DESCRIPTOR(1, 1, 0, (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN), TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
        TUD_MSC_DESCRIPTOR(0, 0, 0x01, 0x81, 64),
    };
    static const char langid[4] = {0x09, 0x04, 0, 0};
    static const char *str_desc[] = {
        langid,
        "Espressif",
        "ESP32-S3 TF Card",
        "C49E7E1C55E4",
    };
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor.device = &dev_desc;
    tusb_cfg.descriptor.full_speed_config = cfg_desc;
    tusb_cfg.descriptor.string = str_desc;
    tusb_cfg.descriptor.string_count = 4;

    err = tinyusb_driver_install(&tusb_cfg);
    if (err != ESP_OK) return fail(err);

    tusb_installed_ = true;
    state_ = State::kActive;
    ESP_LOGI(TAG, "USB MSC active: TF card exposed to PC (do_not_format=true)");
    return true;
}

bool request_exit()
{
    if (state_.load() == State::kIdle) return false;
    if (exit_queued_.exchange(true)) return true;
    state_ = State::kExiting;
    if (xTaskCreate(exit_task, "usb_msc_exit", 4096, nullptr, 5, nullptr) != pdPASS) {
        exit_and_reboot();
    }
    return true;
}

void exit_and_reboot()
{
    ESP_LOGI(TAG, "USB MSC exit: uninstall TinyUSB then reboot to factory desktop");
    if (tusb_installed_) {
        tinyusb_driver_uninstall();
        tusb_installed_ = false;
    }
    vTaskDelay(pdMS_TO_TICKS(400));
    set_force_factory_boot();
    esp_restart();
}

#ifdef DESKTOP_POWER_HOST_TEST
void reset_for_test()
{
    state_ = State::kIdle;
    error_ = 0;
    exit_queued_ = false;
    tusb_installed_ = false;
    exit_queued_ = false;
}
#endif

} // namespace usb_msc

