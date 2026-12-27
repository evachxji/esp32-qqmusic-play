#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "sdkconfig.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_rom_gpio.h"
#include "bootloader_common.h"
#include "bootloader_utility.h"
#include "bootloader_flash_priv.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_periph.h"
#include "soc/usb_serial_jtag_reg.h"
#include "soc/reset_reasons.h"

#define USB_BOOT_OTADATA_OFFSET   0xd000
#define USB_BOOT_USB_TOOL_OTA_SEQ 2
#define USB_JTAG_POLL_MS          450

static void get_usb_tool_slot_info(uint32_t *out_app_count, uint32_t *out_tool_slot)
{
    uint32_t app_count = 0, tool_slot = 0;
    const uint8_t *pt = (const uint8_t *)bootloader_mmap(0x8000, 0x1000);
    if (pt) {
        for (int i = 0; i < 32; i++) {
            const uint8_t *e = pt + i * 32;
            uint16_t magic = (uint16_t)e[0] | ((uint16_t)e[1] << 8);
            if (magic != 0x50AA) break;
            if (e[2] == 0x00 && e[3] >= 0x10 && e[3] <= 0x1F) {
                if (strncmp((const char *)&e[12], "usb_tool", 8) == 0) {
                    tool_slot = app_count;
                }
                app_count++;
            }
        }
        bootloader_munmap(pt);
    }
    *out_app_count = app_count ? app_count : 1;
    *out_tool_slot = tool_slot;
}

static uint32_t read_active_ota_seq(void)
{
    const esp_ota_select_entry_t *map = (const esp_ota_select_entry_t *)bootloader_mmap(USB_BOOT_OTADATA_OFFSET, 0x2000);
    if (!map) return 0xFFFFFFFFU;
    esp_ota_select_entry_t a = map[0], b = map[1];
    bootloader_munmap(map);
    bool va = (a.ota_seq != 0xFFFFFFFFU && a.ota_seq != 0 && a.ota_state != 3 && a.ota_state != 4 && a.crc == bootloader_common_ota_select_crc(&a));
    bool vb = (b.ota_seq != 0xFFFFFFFFU && b.ota_seq != 0 && b.ota_state != 3 && b.ota_state != 4 && b.crc == bootloader_common_ota_select_crc(&b));
    if (!va && !vb) return 0xFFFFFFFFU;
    if (va && vb) return (a.ota_seq >= b.ota_seq) ? a.ota_seq : b.ota_seq;
    return va ? a.ota_seq : b.ota_seq;
}

static void bootloader_write_otadata_usb_tool(void)
{
    uint32_t app_count = 1, tool_slot = 0;
    get_usb_tool_slot_info(&app_count, &tool_slot);
    uint32_t prev_seq = read_active_ota_seq();
    uint32_t seq = (prev_seq == 0xFFFFFFFFU || prev_seq == 0) ? 1 : (prev_seq + 1);
    while (((seq - 1) % app_count) != tool_slot) {
        seq++;
    }

    esp_ota_select_entry_t entry;
    memset(&entry, 0xFF, sizeof(entry));
    entry.ota_seq = seq;
    memset(entry.seq_label, 0, sizeof(entry.seq_label));
    entry.ota_state = 0xFFFFFFFFU; /* ESP_OTA_IMG_UNDEFINED */
    entry.crc = bootloader_common_ota_select_crc(&entry);

    bootloader_flash_erase_sector((USB_BOOT_OTADATA_OFFSET + 0x1000) / 0x1000);
    bootloader_flash_erase_sector(USB_BOOT_OTADATA_OFFSET / 0x1000);
    esp_err_t err = bootloader_flash_write(USB_BOOT_OTADATA_OFFSET, &entry, sizeof(entry), false);
    ESP_LOGI("usb_boot", "select usb_tool (slot %u/%u, seq=%u) otadata write: 0x%x", tool_slot, app_count, seq, err);
}

static bool partition_table_has_usb_tool(void)
{
    const uint8_t *pt = (const uint8_t *)bootloader_mmap(0x8000, 0x1000);
    if (!pt) return false;
    bool found = false;
    for (int i = 0; i < 32; i++) {
        const uint8_t *e = pt + i * 32;
        uint16_t magic = (uint16_t)e[0] | ((uint16_t)e[1] << 8);
        if (magic != 0x50AA) break;
        if (e[2] == 0x00 && e[3] == 0x11 && strncmp((const char *)&e[12], "usb_tool", 8) == 0) {
            found = true;
            break;
        }
    }
    bootloader_munmap(pt);
    return found;
}

static bool plus_button_held(void)
{
    const uint32_t pin = 4; /* KEY_PLUS */
    esp_rom_gpio_pad_select_gpio(pin);
    gpio_ll_input_enable(&GPIO, pin);
    esp_rom_gpio_pad_pullup_only(pin);
    esp_rom_delay_us(50000);
    if (gpio_ll_get_level(&GPIO, pin) != 0) return false;
    esp_rom_delay_us(100000);
    return gpio_ll_get_level(&GPIO, pin) == 0;
}

static bool usb_host_data_detected(void)
{
    const uint32_t mask = USB_SERIAL_JTAG_SOF_INT_RAW |
                          USB_SERIAL_JTAG_USB_BUS_RESET_INT_RAW |
                          USB_SERIAL_JTAG_IN_TOKEN_REC_IN_EP1_INT_RAW;
    REG_WRITE(USB_SERIAL_JTAG_INT_CLR_REG, mask);
    int hits = 0;
    for (int elapsed = 0; elapsed < USB_JTAG_POLL_MS * 1000; elapsed += 5000) {
        uint32_t raw = REG_READ(USB_SERIAL_JTAG_INT_RAW_REG);
        if (raw & mask) {
            hits++;
            REG_WRITE(USB_SERIAL_JTAG_INT_CLR_REG, mask);
            if (hits >= 3) {
                ESP_LOGI("usb_boot", "USB host SOF/data traffic detected (hits=%d)", hits);
                return true;
            }
        }
        esp_rom_delay_us(5000);
    }
    ESP_LOGI("usb_boot", "No USB host data traffic within %d ms (hits=%d)", USB_JTAG_POLL_MS, hits);
    return false;
}


#define RTC_FLAG_ADDR   0x50001800U
#define RTC_FLAG_MAGIC  0x55424631U
#define RTC_CMD_FACTORY 0x000000FAU

static volatile uint32_t *rtc_flag_words(void)
{
    return (volatile uint32_t *)RTC_FLAG_ADDR;
}

static bool rtc_force_factory_check_and_clear(void)
{
    volatile uint32_t *w = rtc_flag_words();
    uint32_t m = w[0], cmd = w[1], chk = w[2];
    __asm__ volatile("" ::: "memory");
    if (m == RTC_FLAG_MAGIC && chk == (RTC_FLAG_MAGIC ^ cmd ^ 0xA5A5A5A5U)) {
        w[0] = 0; w[1] = 0; w[2] = 0;
        __asm__ volatile("" ::: "memory");
        return (cmd == RTC_CMD_FACTORY);
    }
    return false;
}

/* Return true if otadata explicitly selects a non-usb_tool OTA slot (e.g. ota_0 xiaozhi). */
static bool otadata_selects_other_ota(void)
{
    uint32_t app_count = 1, tool_slot = 0;
    get_usb_tool_slot_info(&app_count, &tool_slot);
    uint32_t seq = read_active_ota_seq();
    if (seq == 0xFFFFFFFFU) return false; /* factory/empty otadata */
    uint32_t slot = (seq - 1) % app_count;
    return (slot != tool_slot);
}

void bootloader_hooks_include(void)
{
}

void bootloader_after_init(void)
{
    int rr = esp_rom_get_reset_reason(0);
    bool force_factory = rtc_force_factory_check_and_clear();
    bool manual_plus = plus_button_held();
    bool other_ota = otadata_selects_other_ota();
    ESP_LOGI("usb_boot", "boot check: rr=%d force_fac=%d plus=%d other_ota=%d",
              rr, (int)force_factory, (int)manual_plus, (int)other_ota);

    if (force_factory) {
        return; /* otadata already points to factory (empty); never override */
    }

    bool choose_usb_tool = false;
    if (manual_plus) {
        choose_usb_tool = true;
    } else if (!other_ota) {
        if (usb_host_data_detected()) {
            choose_usb_tool = true;
        }
    }

    if (choose_usb_tool) {
        if (partition_table_has_usb_tool()) {
            bootloader_write_otadata_usb_tool();
        } else {
            ESP_LOGE("usb_boot", "usb_tool partition missing; boot factory instead");
        }
    }
}
