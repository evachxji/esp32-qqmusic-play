// Host-only API doubles. Run the actual target transition and reconnect code.
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <cstring>
using std::string;
#ifdef _WIN32
int setenv(const char*,const char*,int){return 0;}
#endif
using esp_err_t=int; using esp_event_base_t=int; using gpio_num_t=int;
using lv_indev_t=int; using nvs_handle_t=int; using esp_sntp_config_t=int;
constexpr int GPIO_MODE_OUTPUT = 1;
enum { ESP_OK, ESP_ERR_NOT_FOUND, ESP_ERR_INVALID_SIZE, ESP_ERR_NO_MEM, ESP_ERR_WIFI_NOT_STARTED,
       ESP_ERR_SLEEP_REJECT, WIFI_EVENT, WIFI_EVENT_SCAN_DONE, WIFI_EVENT_STA_DISCONNECTED,
       IP_EVENT, IP_EVENT_STA_GOT_IP, ESP_EVENT_ANY_ID, WIFI_IF_STA, WIFI_MODE_STA, WIFI_STORAGE_RAM,
       ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, NVS_READONLY, ESP_SLEEP_WAKEUP_GPIO,
       GPIO_INTR_LOW_LEVEL, GPIO_MODE_INPUT, GPIO_PULLUP_ENABLE, LV_INDEV_STATE_PRESSED, pdPASS };
constexpr int GPIO_NUM_5=5, GPIO_NUM_4=4, GPIO_NUM_0=0, GPIO_NUM_21=21, GPIO_NUM_38=38, GPIO_NUM_39=39, GPIO_NUM_40=40, GPIO_NUM_45=45, GPIO_NUM_2=2;
#define ESP_LOGI(...) ((void)0)
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGE(...) ((void)0)
#define ESP_ERROR_CHECK(v) assert((v)==0)
#define ESP_ERROR_CHECK_WITHOUT_ABORT(v) ESP_ERROR_CHECK(v)
#define ESP_RETURN_ON_ERROR(v,...) do { if(int e=(v)) return e; } while(false)
#define WIFI_INIT_CONFIG_DEFAULT() {}
#define ESP_NETIF_SNTP_DEFAULT_CONFIG(s) 0
#define pdMS_TO_TICKS(x) (x)
struct esp_partition_t { bool readonly; } partition;
struct wifi_config_t { struct {uint8_t ssid[32],password[64];} sta; };
struct wifi_init_config_t { int nvs_enable; };
struct gpio_config_t {int mode; uint64_t pin_bit_mask; int pull_up_en;};
int boot_presses, light=37, stop_error, sleep_error, key=1, ssid_len=4;
int64_t clock_us;
int prep_error=0;
string calls;
int msc_exit_reqs = 0;
auto esp_partition_find_first(auto...){ return &partition; }
int nvs_flash_init_partition_ptr(esp_partition_t *p){assert(p->readonly); return 0;}
int nvs_open(const char*,int mode,int *h){assert(mode==NVS_READONLY); *h=1; return 0;}
int nvs_get_blob(int,const char *k,void *data,size_t *len){
    if(!strcmp(k,"sta.ssid")){assert(*len==36); memcpy(data,&ssid_len,4); memcpy((char*)data+4,"test",4);}
    else {assert(!strcmp(k,"sta.pswd") && *len==65); memcpy(data,"dummy-pass",10);}
    return 0;
}
void nvs_close(int){}
int esp_netif_init(){return 0;} int esp_event_loop_create_default(){return 0;}
bool esp_netif_create_default_wifi_sta(){return true;}
int esp_wifi_init(wifi_init_config_t *cfg){assert(!cfg->nvs_enable);return 0;}
int esp_wifi_set_storage(int v){assert(v==WIFI_STORAGE_RAM);return 0;}
int esp_wifi_set_mode(int){return 0;} int esp_event_handler_register(auto...){return 0;}
int esp_wifi_set_config(int,wifi_config_t *cfg){assert(!memcmp(cfg->sta.ssid,"test",4)); return 0;}
int esp_netif_sntp_init(int*){return 0;}
int64_t esp_timer_get_time(){return clock_us;}
int esp_wifi_start(){calls+="start ";return 0;}
int esp_wifi_connect(){calls+="connect ";return 0;}
int esp_wifi_stop(){calls+="stop ";return stop_error;}
int bsp_display_brightness_get(){return light;}
int bsp_display_backlight_off(){calls+="off ";light=0;return 0;}
int bsp_display_brightness_set(int value){calls+="restore "; light=value;return 0;}
void settings_cancel_scan(){calls+="cancel ";}

int gpio_wakeup_enable(int pin,int lvl){assert(pin==5 && lvl==GPIO_INTR_LOW_LEVEL);return 0;}
int esp_sleep_enable_gpio_wakeup(){return 0;}
void esp_sleep_disable_wakeup_source(int){} void gpio_wakeup_disable(int){}
int esp_light_sleep_start();
void vTaskDelay(int){calls+="wait ";key=0;clock_us+=100000;}
int pin_lvl[64]; int gpio_set_level(int pin,int v){pin_lvl[pin]=v;return 0;} int gpio_get_level(int pin){return pin_lvl[pin];}
int held2=1; int gpio_hold_en(int p){if(p==2)held2=1;return 0;} int gpio_hold_dis(int p){if(p==2)held2=0;return 0;}
int gpio_config(auto*){return 0;} int xTaskCreate(auto...){return pdPASS;}
int rtc_gpio_init(int){return 0;} int rtc_gpio_deinit(int){return 0;}
int rtc_gpio_set_direction(int, int){return 0;}
int rtc_gpio_pullup_en(int){return 0;} int rtc_gpio_pulldown_dis(int){return 0;}
enum { RTC_GPIO_MODE_INPUT_ONLY = 0 };
int deep_sleep_wake_cfg = 0, deep_sleep_calls = 0;
int esp_sleep_enable_ext0_wakeup(int pin, int lvl){ if (pin==5 && lvl==0) deep_sleep_wake_cfg=1; return 0; }
void esp_deep_sleep_start(){ deep_sleep_calls++; }
void settings_service_poll(bool){}
#include "usb_msc_ctrl.hpp"
#include "music_cast_ctrl.hpp"
namespace music_cast {
Snapshot snapshot() { return {}; }
}
namespace usb_msc {
State state() { return State::kIdle; }
int error_code() { return 0; }
bool is_active() { return false; }
bool start() { return true; }
bool request_exit() { msc_exit_reqs++; return true; }
void exit_and_reboot() {}
}
using lv_event_t=int; using lv_timer_t=int;
enum {LV_EVENT_ALL, LV_EVENT_PRESSED, LV_EVENT_RELEASED};
int lv_event_get_code(lv_event_t *e){return *e;}
void (*touch_cb)(lv_event_t*); void (*timer_cb)(lv_timer_t*);
void lv_indev_add_event_cb(int*,auto cb,int,void*){touch_cb=cb;}
void lv_timer_create(auto cb,int,int*){timer_cb=cb;}
int lv_indev_get_state(int *state){return *state;}
void *lv_timer_get_user_data(int *t){return t;}
struct lv_point_t { int x, y; };
void *lv_event_get_user_data(lv_event_t*){return nullptr;}
void lv_indev_get_point(lv_indev_t*, lv_point_t *p){p->x=0;p->y=0;}
bool lvgl_paused=false, touch_enabled=true;
int bsp_display_lock(int32_t){return 0;}
void bsp_display_unlock(){}
int esp_lv_adapter_pause(int32_t){lvgl_paused=true; calls+="pause "; return 0;}
int esp_lv_adapter_resume(){lvgl_paused=false; calls+="resume "; return 0;}
void lv_indev_reset(lv_indev_t*, int*){calls+="reset "; }
void lv_indev_enable(lv_indev_t*, bool en){touch_enabled=en; calls += en ? "touch_on " : "touch_off "; }
#include "power.cpp"
int esp_light_sleep_start(){
    assert(!running && !light);
    calls+="sleep ";
    net_event(nullptr,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,nullptr);
    return sleep_error;
}
int main(){
    int event=LV_EVENT_PRESSED, held=LV_INDEV_STATE_PRESSED;
    watch_touch(&held);
    touch_cb(&event); assert(touched.exchange(false));
    timer_cb(&held); assert(touched.exchange(false));
    event=LV_EVENT_RELEASED; touch_cb(&event); assert(touched.exchange(false));
    wifi_config_t cfg={};
    assert(load_station(cfg)==0 && !memcmp(cfg.sta.password,"dummy-pass",10));
    ssid_len=33; assert(load_station(cfg)==ESP_ERR_INVALID_SIZE);
    ssid_len=4; assert(init_wifi()==0); radio_ready=true;
    service_wifi(); assert(calls=="start connect ");
    calls.clear(); int saved_b=0;
    lv_indev_t fake_tp = 1; watch_touch(&fake_tp);
    assert(enter_standby(&saved_b) && light==0 && running==false && saved_b==37);
    assert(lvgl_paused && !touch_enabled); // LVGL and touch must be closed during standby
    assert(calls=="pause touch_off reset off cancel stop " && light==0);
    calls.clear(); exit_standby(37);
    assert(!lvgl_paused && touch_enabled);
    assert(calls=="resume touch_on reset restore start connect " && light==37 && running);
    calls.clear(); stop_error=99;
    assert(!enter_standby(&saved_b) && light==37 && running);
    assert(!lvgl_paused && touch_enabled); // aborted standby must roll back LVGL + touch
    assert(calls=="pause touch_off reset off cancel stop resume touch_on reset restore ");
    stop_error=0; calls.clear();
    saved_ap=true; calls.clear();net_event(nullptr,WIFI_EVENT,WIFI_EVENT_STA_DISCONNECTED,nullptr);
    service_wifi(); clock_us=4999000; service_wifi(); assert(calls.empty());
    clock_us=5000000; service_wifi(); assert(calls=="connect ");
    pin_lvl[2]=1; pin_lvl[5]=1; light=60;
    enter_power_off();
    assert(pin_lvl[2]==0 && held2==0 && light==0 && !running);
    assert(deep_sleep_wake_cfg==1 && deep_sleep_calls==1);
    puts("PASS: read-only STA, transition order, brightness, stop error, fallback, no AP and retry");
}








