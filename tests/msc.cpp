#include "msc_all_stubs.hpp"

string calls;
int sd_init_ret = ESP_OK, install_ret = ESP_OK, unmount_ret = ESP_OK, sd_fail_once = 0;
int restart_count = 0, task_create_count = 0, fat_flags_ok = 0, force_flag_set = 0;
void (*captured_task)(void*) = nullptr; void *captured_arg = nullptr;

int test_sd_host_init() { calls += "hinit "; return 0; }

extern "C" {
sdmmc_card_t *bsp_sdcard_get_handle(void) { static sdmmc_card_t c; return &c; }
int bsp_sdcard_unmount(void) { calls += "unmount "; return unmount_ret; }
int sdmmc_host_init_slot(int, const sdmmc_slot_config_t*) { calls += "slot "; return ESP_OK; }
int sdmmc_card_init(const sdmmc_host_t*, sdmmc_card_t*) { calls += "sd_init "; if (sd_fail_once && --sd_fail_once >= 0) return ESP_ERR_TIMEOUT; return sd_init_ret; }
int tinyusb_msc_new_storage_sdmmc(const tinyusb_msc_storage_config_t *c, tinyusb_msc_storage_handle_t *h) {
    fat_flags_ok = (c->fat_fs.do_not_format && !c->fat_fs.config.format_if_mount_failed && c->mount_point == TINYUSB_MSC_STORAGE_MOUNT_USB);
    *h = (void*)0x1234;
    calls += "storage "; return ESP_OK;
}
int tinyusb_driver_install(const tinyusb_config_t*) { calls += "install "; return install_ret; }
int tinyusb_driver_uninstall(void) { calls += "uninstall "; return ESP_OK; }
int vTaskDelay(int) { return 0; }
int xTaskCreate(void (*fn)(void*), const char*, int, void *arg, int, void*) { task_create_count++; captured_task = fn; captured_arg = arg; return 1; }
void esp_restart(void) { restart_count++; calls += "restart "; }
void vTaskDelete(void*) {}
}
void test_set_force_factory() { force_flag_set++; calls += "force_fac "; }

#define DESKTOP_POWER_HOST_TEST 1
#include "usb_msc_ctrl.cpp"

int main() {
    calls.clear(); assert(usb_msc::start());
    assert(usb_msc::is_active() && usb_msc::state() == usb_msc::State::kActive);
    assert(calls == "unmount hinit slot sd_init storage install ");
    assert(fat_flags_ok == 1);

    calls.clear();
    assert(usb_msc::request_exit());
    assert(usb_msc::request_exit());
    assert(task_create_count == 1 && usb_msc::state() == usb_msc::State::kExiting);
    captured_task(captured_arg);
    assert(calls == "uninstall force_fac restart ");
    assert(restart_count == 1 && force_flag_set == 1);

    usb_msc::reset_for_test();
    calls.clear(); sd_init_ret = ESP_ERR_TIMEOUT;
    assert(!usb_msc::start());
    assert(!usb_msc::is_active() && usb_msc::state() == usb_msc::State::kError);
    assert(usb_msc::error_code() == ESP_ERR_TIMEOUT);
    assert(calls == "unmount hinit slot sd_init sd_init ");
    // Transient first timeout recovers on second attempt
    usb_msc::reset_for_test();
    calls.clear(); sd_init_ret = ESP_OK; sd_fail_once = 1;
    assert(usb_msc::start() && usb_msc::is_active());
    assert(calls == "unmount hinit slot sd_init sd_init storage install ");
    sd_fail_once = 0;
    usb_msc::reset_for_test();
    calls.clear(); sd_init_ret = ESP_OK;

    usb_msc::reset_for_test();
    calls.clear(); unmount_ret = ESP_FAIL;
    assert(!usb_msc::start());
    assert(calls == "unmount ");
    unmount_ret = ESP_OK;

    puts("PASS: MSC unmount-before-raw-SD, no-format, exit sequence, failure cleanup");
}
