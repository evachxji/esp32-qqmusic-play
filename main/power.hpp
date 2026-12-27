#pragma once
#include "lvgl.h"

void watch_touch(lv_indev_t *touch);
void start_power_task();
bool wifi_connected();

void set_music_cast_pwr_intercept(bool enabled);
bool consume_music_pwr_short_press();
bool consume_boot_open_qq();
