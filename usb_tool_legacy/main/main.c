#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_check.h"
#include "esp_ota_ops.h"
#include "esp_timer.h"
#include "sdmmc_cmd.h"
#include "driver/sdmmc_host.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"
#include "tusb.h"
#include "font_zh.h"

#define TAG "usb_mode"

/* Framebuffer & colors (RGB565 in CPU order, byte-swapped for ST7789 SPI MSB-first) */
#include "ui_shared.h"
#include "music_mode.h"
static uint16_t *s_fb = NULL;
static esp_lcd_panel_handle_t s_panel = NULL;
static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_tp_dev = NULL;

static inline uint16_t sw16(uint16_t c) { return (uint16_t)((c >> 8) | (c << 8)); }


static void fb_fill_rect(int x, int y, int w, int h, uint16_t color)
{
    uint16_t c = sw16(color);
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_W) w = LCD_W - x;
    if (y + h > LCD_H) h = LCD_H - y;
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            s_fb[yy * LCD_W + xx] = c;
        }
    }
}

static void fb_rect_frame(int x, int y, int w, int h, uint16_t color, int thick)
{
    fb_fill_rect(x, y, w, thick, color);
    fb_fill_rect(x, y + h - thick, w, thick, color);
    fb_fill_rect(x, y, thick, h, color);
    fb_fill_rect(x + w - thick, y, thick, h, color);
}

static const zh_glyph_t *find_glyph(uint16_t cp)
{
    for (int i = 0; i < ZH_FONT_COUNT; i++) {
        if (g_zh_font[i].unicode == cp) return &g_zh_font[i];
    }
    return NULL;
}

static uint16_t next_utf8_cp(const char **s)
{
    const uint8_t *p = (const uint8_t *)(*s);
    uint16_t cp;
    if (p[0] < 0x80) { cp = p[0]; *s += 1; }
    else if ((p[0] & 0xE0) == 0xC0 && p[1]) { cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F); *s += 2; }
    else if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) { cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F); *s += 3; }
    else { cp = '?'; *s += 1; }
    return cp;
}

static int text_width(const char *str)
{
    int w = 0;
    const char *s = str;
    while (*s) {
        uint16_t cp = next_utf8_cp(&s);
        const zh_glyph_t *g = find_glyph(cp);
        w += (g ? g->w : 10) + 1;
    }
    return w;
}

static void draw_text(int x, int y, const char *str, uint16_t color)
{
    uint16_t c = sw16(color);
    const char *p = str;
    int cx = x;
    while (*p) {
        uint16_t cp = next_utf8_cp(&p);
        const zh_glyph_t *g = find_glyph(cp);
        if (!g) { cx += 11; continue; }
        int bw = (g->w + 7) / 8;
        for (int row = 0; row < ZH_FONT_H; row++) {
            for (int col = 0; col < g->w; col++) {
                int byte_idx = row * 3 + (col / 8); /* 24px -> 3 bytes per row */
                uint8_t b = g->data[byte_idx];
                if (b & (0x80 >> (col & 7))) {
                    if (cx + col >= 0 && cx + col < LCD_W && y + row >= 0 && y + row < LCD_H) {
                        s_fb[(y + row) * LCD_W + (cx + col)] = c;
                    }
                }
            }
        }
        (void)bw;
        cx += g->w + 1;
    }
}

static void draw_text_center(int y, const char *str, uint16_t color)
{
    int w = text_width(str);
    draw_text((LCD_W - w) / 2, y, str, color);
}

static void fb_flush(void)
{
    esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_fb);
}

/* Buttons */

static void draw_button(const btn_t *b, bool selected)
{
    fb_fill_rect(b->x, b->y, b->w, b->h, b->color);
    if (selected) fb_rect_frame(b->x, b->y, b->w, b->h, C_BORDER, 3);
    int ty = b->sub ? (b->y + 12) : (b->y + (b->h - ZH_FONT_H) / 2);
    int tw = text_width(b->title);
    draw_text(b->x + (b->w - tw) / 2, ty, b->title, C_TEXT);
    if (b->sub) draw_text_center(b->y + b->h - 28, b->sub, C_TEXT);
}

static esp_err_t lcd_and_tp_init(void)
{
    /* Backlight GPIO46 active high */
    gpio_config_t bl_cfg = {
        .pin_bit_mask = 1ULL << GPIO_NUM_46,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&bl_cfg);
    gpio_set_level(GPIO_NUM_46, 1);

    spi_bus_config_t buscfg = {
        .sclk_io_num = GPIO_NUM_38,
        .mosi_io_num = GPIO_NUM_39,
        .miso_io_num = GPIO_NUM_NC,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = LCD_W * LCD_H * 2 + 16,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &buscfg, SPI_DMA_CH_AUTO), TAG, "spi bus init fail");

    esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = GPIO_NUM_21,
        .dc_gpio_num = GPIO_NUM_45,
        .spi_mode = 3,
        .pclk_hz = 40 * 1000 * 1000,
        .trans_queue_depth = 2,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    esp_lcd_panel_io_handle_t io_handle = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_cfg, &io_handle), TAG, "lcd io fail");

    esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = GPIO_NUM_40,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_st7789(io_handle, &panel_cfg, &s_panel), TAG, "st7789 new fail");
    esp_lcd_panel_reset(s_panel);
    esp_lcd_panel_init(s_panel);
    esp_lcd_panel_invert_color(s_panel, true);
    esp_lcd_panel_disp_on_off(s_panel, true);

    s_fb = (uint16_t *)malloc(LCD_W * LCD_H * sizeof(uint16_t));
    if (!s_fb) return ESP_ERR_NO_MEM;
    fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
    fb_flush();

    /* Touch CST816S on shared I2C bus (SCL=41, SDA=42), RST=47 */
    gpio_config_t rst_cfg = {
        .pin_bit_mask = 1ULL << GPIO_NUM_47,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rst_cfg);
    gpio_set_level(GPIO_NUM_47, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(GPIO_NUM_47, 1);
    vTaskDelay(pdMS_TO_TICKS(60));

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = GPIO_NUM_42,
        .scl_io_num = GPIO_NUM_41,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_RETURN_ON_ERROR(i2c_new_master_bus(&bus_cfg, &s_i2c_bus), TAG, "i2c bus fail");
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x15,
        .scl_speed_hz = 400000,
    };
    ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_tp_dev), TAG, "tp dev add fail");
    ESP_LOGI(TAG, "LCD & CST816S touch initialized");
    return ESP_OK;
}

static bool tp_read_point(int *px, int *py)
{
    uint8_t reg = 0x02;
    uint8_t data[6] = {0};
    if (i2c_master_transmit_receive(s_tp_dev, &reg, 1, data, 6, 60) != ESP_OK) return false;
    int fingers = data[0] & 0x0F;
    int x = ((data[1] & 0x0F) << 8) | data[2];
    int y = ((data[3] & 0x0F) << 8) | data[4];
    if (fingers > 0 && x < 240 && y < 240) {
        *px = x;
        *py = y;
        return true;
    }
    return false;
}

static bool point_in(const btn_t *b, int x, int y)
{
    return x >= b->x && x <= b->x + b->w && y >= b->y && y <= b->y + b->h;
}

/* Generic UI input: returns 0 none, 1 tap button A, 2 tap button B, 3 button cycle (PWR), 4 button confirm (+/BOOT), 5 PWR in msc mode */
static int poll_input(const btn_t *btns, int n_btns, int *touch_down_idx, bool msc_mode)
{
    static int last_pwr_ms = 0, last_ok_ms = 0;
    int now_ms = (int)(esp_timer_get_time() / 1000);
    static int held_idx = -1;
    static bool touch_was_down = false;

    int tx = 0, ty = 0;
    bool down = tp_read_point(&tx, &ty);
    if (down) {
        if (!touch_was_down) {
            touch_was_down = true;
            held_idx = -1;
            for (int i = 0; i < n_btns; i++) {
                if (point_in(&btns[i], tx, ty)) { held_idx = i; break; }
            }
            ESP_LOGI(TAG, "touch down x=%d y=%d btn=%d", tx, ty, held_idx);
        }
        *touch_down_idx = held_idx;
    } else if (touch_was_down) {
        touch_was_down = false;
        int idx = held_idx;
        *touch_down_idx = -1;
        held_idx = -1;
        if (idx >= 0) return (n_btns > 2) ? (20 + idx) : ((idx == 0) ? 1 : 2);
    }

    /* Physical buttons (active low): PWR=GPIO5, KEY_PLUS=GPIO4, BOOT/KEY_MINUS=GPIO0 */
    gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << GPIO_NUM_5) | (1ULL << GPIO_NUM_4) | (1ULL << GPIO_NUM_0),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&in_cfg);

    if (gpio_get_level(GPIO_NUM_5) == 0) {
        if (now_ms - last_pwr_ms > 500) { last_pwr_ms = now_ms; return msc_mode ? 5 : 3; }
    }
    if (!msc_mode && (gpio_get_level(GPIO_NUM_4) == 0 || gpio_get_level(GPIO_NUM_0) == 0)) {
        if (now_ms - last_ok_ms > 500) { last_ok_ms = now_ms; return 4; }
    }
    return 0;
}

static void set_rtc_force_factory_once(void)
{
    volatile uint32_t *w = (volatile uint32_t *)0x50001800U;
    w[0] = 0x55424631U;
    w[1] = 0x000000FAU;
    w[2] = 0x55424631U ^ 0x000000FAU ^ 0xA5A5A5A5U;
    __asm__ volatile("" ::: "memory");
}

static void set_boot_factory_now(void)
{
    const esp_partition_t *fac = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_APP_FACTORY, NULL);
    if (fac) {
        esp_err_t err = esp_ota_set_boot_partition(fac);
        ESP_LOGI(TAG, "set boot to factory: 0x%x", err);
    }
}

static btn_t g_choice_btns[3] = {
    { .x = 16, .y = 48,  .w = 208, .h = 54, .title = "仅充电",     .sub = NULL, .color = C_GREEN },
    { .x = 16, .y = 112, .w = 208, .h = 54, .title = "传输文件",   .sub = NULL, .color = C_BLUE },
    { .x = 16, .y = 176, .w = 208, .h = 54, .title = "音箱放收藏", .sub = NULL, .color = C_DARKBLUE },
};

static void draw_chooser(int sel)
{
    fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
    draw_text_center(14, "USB 连接模式", C_TEXT);
    for (int i = 0; i < 3; i++) draw_button(&g_choice_btns[i], sel == i);
    fb_flush();
}

/* UI helpers shared with music_mode.c */
void ui_fill_rect(int x, int y, int w, int h, uint16_t color) { fb_fill_rect(x, y, w, h, color); }
void ui_draw_button(const btn_t *b, bool selected) { draw_button(b, selected); }
void ui_draw_text_center(int y, const char *str, uint16_t color) { draw_text_center(y, str, color); }
void ui_flush(void) { fb_flush(); }
int ui_poll_input(const btn_t *btns, int n_btns, bool msc_mode)
{
    int down_idx = -1;
    return poll_input(btns, n_btns, &down_idx, msc_mode);
}

void ui_draw_text_fit(int x, int y, const char *str, int max_w, uint16_t color)
{
    uint16_t c = sw16(color);
    const char *p = str;
    int cx = x;
    while (*p) {
        uint16_t cp = next_utf8_cp(&p);
        const zh_glyph_t *g = find_glyph(cp);
        if (!g) { cx += 11; continue; }
        if (cx - x + g->w > max_w) break;
        for (int row = 0; row < ZH_FONT_H; row++) {
            for (int col = 0; col < g->w; col++) {
                uint8_t b = g->data[row * 3 + (col / 8)];
                if (b & (0x80 >> (col & 7))) {
                    if (cx + col >= 0 && cx + col < LCD_W && y + row >= 0 && y + row < LCD_H) {
                        s_fb[(y + row) * LCD_W + (cx + col)] = c;
                    }
                }
            }
        }
        cx += g->w + 1;
    }
}

/* USB MSC descriptors */
#define EPNUM_MSC 1
#define TUSB_DESC_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_MSC_DESC_LEN)
enum { ITF_NUM_MSC = 0, ITF_NUM_TOTAL };
enum { EDPT_MSC_OUT = 0x01, EDPT_MSC_IN = 0x81 };

static tusb_desc_device_t descriptor_config = {
    .bLength = sizeof(descriptor_config),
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
static uint8_t const msc_fs_configuration_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_NUM_TOTAL, 0, TUSB_DESC_TOTAL_LEN, TUSB_DESC_CONFIG_ATT_REMOTE_WAKEUP, 100),
    TUD_MSC_DESCRIPTOR(ITF_NUM_MSC, 0, EDPT_MSC_OUT, EDPT_MSC_IN, 64),
};
static char const *string_desc_arr[] = {
    (const char[]) { 0x09, 0x04 },
    "Espressif",
    "ESP32-S3 TF Card",
    "C49E7E1C55E4",
};

static btn_t g_msc_exit_btn = {
    .x = 20, .y = 104, .w = 200, .h = 56, .title = "退出返回桌面", .sub = NULL, .color = C_RED
};

static void draw_msc_screen(void)
{
    fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
    draw_text_center(44, "传输文件", C_TEXT);
    draw_button(&g_msc_exit_btn, true);
    fb_flush();
}

static esp_err_t start_usb_msc_mode(void)
{
    /* Initialize SDMMC raw card (no FATFS mounted on ESP side) */
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT;
    sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_cfg.width = 1;
    slot_cfg.clk = GPIO_NUM_16;
    slot_cfg.cmd = GPIO_NUM_15;
    slot_cfg.d0 = GPIO_NUM_17;
    slot_cfg.d1 = slot_cfg.d2 = slot_cfg.d3 = GPIO_NUM_NC;
    slot_cfg.d4 = slot_cfg.d5 = slot_cfg.d6 = slot_cfg.d7 = GPIO_NUM_NC;
    slot_cfg.cd = SDMMC_SLOT_NO_CD;
    slot_cfg.wp = SDMMC_SLOT_NO_WP;
    slot_cfg.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    sdmmc_card_t *card = (sdmmc_card_t *)calloc(1, sizeof(sdmmc_card_t));
    if (!card) return ESP_ERR_NO_MEM;
    ESP_RETURN_ON_ERROR((*host.init)(), TAG, "sd host init fail");
    ESP_RETURN_ON_ERROR(sdmmc_host_init_slot(host.slot, &slot_cfg), TAG, "sd slot init fail");
    esp_err_t ret = sdmmc_card_init(&host, card);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "sd card init fail 0x%x", ret);
        return ret;
    }
    sdmmc_card_print_info(stdout, card);

    tinyusb_msc_storage_config_t storage_cfg = {
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .fat_fs = {
            .base_path = NULL,
            .config = { .format_if_mount_failed = false, .max_files = 5 },
            .format_flags = 0,
            .do_not_format = true,
        },
        .medium.card = card,
    };
    tinyusb_msc_storage_handle_t msc_hdl = NULL;
    ret = tinyusb_msc_new_storage_sdmmc(&storage_cfg, &msc_hdl);
    if (ret != ESP_OK) return ret;

    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.descriptor.device = &descriptor_config;
    tusb_cfg.descriptor.full_speed_config = msc_fs_configuration_desc;
    tusb_cfg.descriptor.string = string_desc_arr;
    tusb_cfg.descriptor.string_count = sizeof(string_desc_arr) / sizeof(string_desc_arr[0]);
    return tinyusb_driver_install(&tusb_cfg);
}

void app_main(void)
{
    /* Keep board power latched (BAT_EN) */
    gpio_config_t pwr_cfg = {
        .pin_bit_mask = 1ULL << GPIO_NUM_2,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&pwr_cfg);
    gpio_set_level(GPIO_NUM_2, 1);

    /* Default otadata back to factory right away so power loss/reboot is safe. */
    set_boot_factory_now();

    if (lcd_and_tp_init() != ESP_OK) {
        ESP_LOGE(TAG, "display init failed");
    }

    int sel = 0;
    draw_chooser(sel);

    while (true) {
        int down_idx = -1;
        int ev = poll_input(g_choice_btns, 3, &down_idx, false);
        if (ev == 3) {
            sel = (sel + 1) % 3;
            draw_chooser(sel);
            continue;
        }
        int act = -1;
        if (ev >= 20 && ev < 23) act = ev - 20;
        else if (ev == 4) act = sel;

        if (act == 0) {
            fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
            draw_text_center(96, "正在进入桌面", C_TEXT);
            fb_flush();
            set_boot_factory_now();
            set_rtc_force_factory_once();
            vTaskDelay(pdMS_TO_TICKS(250));
            esp_restart();
        } else if (act == 2) {
            music_mode_run();
            draw_chooser(sel);
        } else if (act == 1) {
            fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
            draw_text_center(80, "正在启动U盘模式", C_TEXT);
            draw_text_center(112, "请稍候", C_MUTED);
            fb_flush();
            vTaskDelay(pdMS_TO_TICKS(300));

            esp_err_t ret = start_usb_msc_mode();
            if (ret != ESP_OK) {
                fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
                draw_text_center(56, "未找到存储卡", C_RED);
                draw_text_center(88, "或无法读取存储卡", C_MUTED);
                btn_t back_btn = { .x = 40, .y = 160, .w = 160, .h = 52, .title = "返回", .sub = NULL, .color = C_BLUE };
                draw_button(&back_btn, true);
                fb_flush();
                while (true) {
                    int d2 = -1;
                    int e2 = poll_input(&back_btn, 1, &d2, false);
                    if (e2 == 1 || e2 == 4 || e2 == 3 || e2 == 5) break;
                    vTaskDelay(pdMS_TO_TICKS(30));
                }
                draw_chooser(sel);
                continue;
            }

            draw_msc_screen();
            while (true) {
                int d2 = -1;
                int e2 = poll_input(&g_msc_exit_btn, 1, &d2, true);
                if (e2 == 1 || e2 == 2 || e2 == 5) {
                    fb_fill_rect(0, 0, LCD_W, LCD_H, C_BG);
                    draw_text_center(88, "正在断开U盘", C_TEXT);
                    draw_text_center(120, "重启进入桌面", C_MUTED);
                    fb_flush();
                    tinyusb_driver_uninstall();
                    set_boot_factory_now();
                    set_rtc_force_factory_once();
                    vTaskDelay(pdMS_TO_TICKS(500));
                    esp_restart();
                }
                vTaskDelay(pdMS_TO_TICKS(25));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(25));
    }
}

