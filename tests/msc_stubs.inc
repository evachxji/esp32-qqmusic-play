#pragma once
#include <cassert>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <string>
using std::string;

#define ESP_OK 0
#define ESP_FAIL 1
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_TIMEOUT 0x107
#define ESP_LOGE(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define pdMS_TO_TICKS(x) (x)
#define pdPASS 1
#define TUSB_DESC_DEVICE 1
#define TUSB_CLASS_MISC 239
#define MISC_SUBCLASS_COMMON 2
#define MISC_PROTOCOL_IAD 1
#define CFG_TUD_ENDPOINT0_SIZE 64
#define TUD_CONFIG_DESC_LEN 9
#define TUD_MSC_DESC_LEN 32
#define TUD_CONFIG_DESCRIPTOR(a,b,c,d,e,f) 0
#define TUD_MSC_DESCRIPTOR(a,b,c,d,e) 0
#define TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP 0x20

enum { GPIO_NUM_NC=-1, GPIO_NUM_15=15, GPIO_NUM_16=16, GPIO_NUM_17=17,
       SDMMC_SLOT_NO_CD=-1, SDMMC_SLOT_NO_WP=-1, SDMMC_SLOT_FLAG_INTERNAL_PULLUP=1,
       SDMMC_FREQ_DEFAULT=20000, TINYUSB_MSC_STORAGE_MOUNT_USB=0 };

struct sdmmc_card_t {};
struct sdmmc_slot_config_t { int clk,cmd,d0,d1,d2,d3,d4,d5,d6,d7,cd,wp,width; unsigned flags; };
int test_sd_host_init();
struct sdmmc_host_t { int (*init)(); int slot; int max_freq_khz; };
#define SDMMC_HOST_DEFAULT() sdmmc_host_t{test_sd_host_init, 1, SDMMC_FREQ_DEFAULT}

struct FakeFatCfg { bool format_if_mount_failed; int max_files; };
struct tinyusb_msc_storage_config_t {
    int mount_point;
    struct { const char *base_path; FakeFatCfg config; unsigned format_flags; bool do_not_format; } fat_fs;
    struct { sdmmc_card_t *card; } medium;
};
using tinyusb_msc_storage_handle_t = void*;
struct tusb_desc_device_t { unsigned char bLength,bDescriptorType; unsigned short bcdUSB; unsigned char bDeviceClass,bDeviceSubClass,bDeviceProtocol,bMaxPacketSize0; unsigned short idVendor,idProduct,bcdDevice; unsigned char iManufacturer,iProduct,iSerialNumber,bNumConfigurations; };
struct tinyusb_config_t { struct { const tusb_desc_device_t *device; const uint8_t *full_speed_config; const char *const *string; unsigned string_count; } descriptor; };
#define TINYUSB_DEFAULT_CONFIG() tinyusb_config_t{}

extern string calls;
extern int sd_init_ret, install_ret, unmount_ret;
extern int restart_count, task_create_count, fat_flags_ok, force_flag_set;
extern void (*captured_task)(void*);
extern void *captured_arg;

#ifdef __cplusplus
extern "C" {
#endif
sdmmc_card_t *bsp_sdcard_get_handle(void);
int bsp_sdcard_unmount(void);
int sdmmc_host_init_slot(int, const sdmmc_slot_config_t*);
int sdmmc_card_init(const sdmmc_host_t*, sdmmc_card_t*);
int tinyusb_msc_new_storage_sdmmc(const tinyusb_msc_storage_config_t*, tinyusb_msc_storage_handle_t*);
int tinyusb_driver_install(const tinyusb_config_t*);
int tinyusb_driver_uninstall(void);
int vTaskDelay(int);
int xTaskCreate(void (*)(void*), const char*, int, void*, int, void*);
void esp_restart(void);
void vTaskDelete(void*);
#ifdef __cplusplus
}
#endif
