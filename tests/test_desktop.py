from pathlib import Path
import unittest, subprocess, tempfile, re, hashlib, struct, os

ROOT = Path(__file__).resolve().parents[1]
BSP = ROOT / 'components/esp32_s3_touch_lcd_1_54/esp32_s3_touch_lcd_1_54.c'

class Desktop(unittest.TestCase):
    def test_power(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'policy.exe'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-I', ROOT/'main', ROOT/'tests/policy.cpp', '-o', exe], check=True)
            subprocess.run([exe], check=True)

    def test_flow(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'flow.exe'
            for header in re.findall(r'^#include "(.*)"', (ROOT/'main/power.cpp').read_text(), re.M) + ['lvgl.h']:
                if not (ROOT/'main'/header).exists():
                    dst = Path(tmp)/header
                    dst.parent.mkdir(parents=True, exist_ok=True)
                    dst.touch()
            subprocess.run(['g++','-std=c++20','-I',tmp,'-I',ROOT/'main',ROOT/'tests/flow.cpp','-o',exe],check=True)
            subprocess.run([exe],check=True)

    def test_usb_msc_ctrl(self):
        stub_hdr = '#include "msc_all_stubs.hpp"'
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            (t/'msc_all_stubs.hpp').write_text((ROOT/'tests/msc_stubs.inc').read_text(), encoding='utf-8')
            for rel in ['bsp/esp-bsp.h', 'bsp/esp32_s3_touch_lcd_1_54.h', 'driver/sdmmc_host.h', 'sdmmc_cmd.h',
                        'tinyusb.h', 'tinyusb_default_config.h', 'tinyusb_msc.h', 'tusb.h', 'esp_log.h', 'esp_err.h']:
                fp = t/rel; fp.parent.mkdir(parents=True, exist_ok=True); fp.write_text(stub_hdr, encoding='utf-8')
            for rel in ['freertos/FreeRTOS.h', 'freertos/task.h']:
                fp = t/rel; fp.parent.mkdir(parents=True, exist_ok=True); fp.write_text(stub_hdr, encoding='utf-8')
            exe = t/'msc.exe'
            subprocess.run(['g++', '-std=c++20', '-I', str(t), '-I', ROOT/'main', '-x', 'c++', ROOT/'tests/msc.cpp', '-o', str(exe)], check=True)
            subprocess.run([exe], check=True)

    def test_music_cast(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'mc.exe'
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-I', str(ROOT/'main'), str(ROOT/'tests/music_cast.cpp'), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)
        main_src = (ROOT/'main/main.cpp').read_text()
        self.assertIn('MusicCastApp::requestInstance()', main_src)
        ctrl_src = (ROOT/'main/music_cast_ctrl.cpp').read_text()
        self.assertIn('192.168.101.233', ctrl_src)
        self.assertIn('qplay://1', ctrl_src)
        self.assertIn('SetVolume', ctrl_src)
        self.assertIn('RenderingControl:1', ctrl_src)
        qq_src = (ROOT/'main/qq_qr_login.cpp').read_text(encoding='utf-8')
        self.assertIn('esp_crt_bundle_attach', qq_src)
        self.assertNotIn('fetch_cloud_cookie', ctrl_src)
        self.assertNotIn('QQ_MUSIC_COOKIE', ctrl_src)
        self.assertIn('qq_qr::run_login', ctrl_src)
        self.assertIn('SetPlayMode', ctrl_src)
        app_src = (ROOT/'main/music_cast_app.cpp').read_text()
        self.assertIn('music_cast_icons::shuffle', app_src)
        self.assertIn('music_cast_icons::loop', app_src)
        self.assertIn('随机播放', app_src)
        self.assertIn('循环播放', app_src)
        self.assertNotIn('Track %d / %d', app_src)
        self.assertIn('lv_bar_create', app_src)
        self.assertNotIn('Vol %d', app_src)
        self.assertNotIn('"Vol --"', app_src)
        self.assertIn('lv_obj_delete(root_)', app_src)
        self.assertIn('lv_obj_remove_style_all', app_src)
        self.assertIn('lv_font_qq_cjk_16', app_src)
        self.assertIn('InsertTracks', ctrl_src)
        self.assertIn('WiFi reconnected: baseline resynced', ctrl_src)
        self.assertNotIn('vol_delta_ = 0; random_mode_ = false', ctrl_src)
        self.assertIn('stop_playback', ctrl_src)
        self.assertIn('music_cast::stop_playback()', app_src)
        power_src = (ROOT/'main/power.cpp').read_text()
        self.assertIn('music_pwr_intercept', power_src)
        self.assertIn('boot_open_qq', power_src)
        self.assertIn('consume_boot_open_qq()', main_src)
        self.assertIn('set_music_cast_pwr_intercept(true)', app_src)
        self.assertNotIn('(BOOT- / KEY+)', app_src)
        self.assertNotIn('esp_wifi_set_config(', ctrl_src)  # WiFi owned by power.cpp
        parse_src = (ROOT/'main/music_cast_parse.hpp').read_text()
        self.assertIn('GetRadarSong', parse_src)
        self.assertIn('uniform_get_Dissinfo', parse_src)
        self.assertIn('cycle_source', ctrl_src)
        self.assertIn('active_source != music_cast::kSrcDaily', ctrl_src)
        self.assertNotIn('make_btn(root_, 126, 184, 102, 46, "退出"', app_src)
        self.assertIn('music_cast::source_label(last_source_)', app_src)
        self.assertIn('make_btn(root_, 126, 6, 102,', app_src)
        self.assertIn('make_box(root_, 120, 0, 120, 120', app_src)
        self.assertIn('on_source_cycle', app_src)
        font_head = (ROOT/'main/lv_font_qq_cjk_16.c').read_text().splitlines()[:6]
        syms = re.search(r'--symbols (.*)', font_head[3]).group(1)
        for ch in set('收藏刷歌首退出随机播放循环暂停继续下一首'):
            self.assertIn(ch, syms)

    def test_music_cast_parse(self):
        idf_cjson = Path(os.environ.get('IDF_PATH', 'D:/Program Files/esp/v5.5.6/esp-idf')) / 'components/json/cJSON'
        self.assertTrue((idf_cjson / 'cJSON.c').exists())
        with tempfile.TemporaryDirectory() as tmp:
            t = Path(tmp)
            cobj = t / 'cjson.o'
            exe = t / 'mcp.exe'
            subprocess.run(['gcc', '-std=c99', '-O2', '-I', str(idf_cjson), '-c', str(idf_cjson / 'cJSON.c'), '-o', str(cobj)], check=True)
            subprocess.run(['g++', '-std=c++17', '-Wall', '-Werror', '-I', str(ROOT/'main'), '-I', str(idf_cjson),
                            str(ROOT/'tests/music_cast_parse.cpp'), str(cobj), '-o', str(exe)], check=True)
            subprocess.run([str(exe)], check=True)

    def test_usb_msc_integration(self):
        main_src = (ROOT/'main/main.cpp').read_text()
        self.assertIn('UsbMscApp::requestInstance()', main_src)
        power_src = (ROOT/'main/power.cpp').read_text()
        self.assertIn('usb_msc::request_exit()', power_src)
        app_src = (ROOT/'main/usb_msc_app.cpp').read_text()
        self.assertIn('xTaskCreate(start_task', app_src)
        self.assertNotIn('usb_msc::start();\n', app_src.split('bool UsbMscApp::run()')[1].split('void UsbMscApp::start_task')[0])
        ctrl_src = (ROOT/'main/usb_msc_ctrl.cpp').read_text()
        self.assertIn('do_not_format = true', ctrl_src)
        self.assertIn('format_if_mount_failed = false', ctrl_src)
        self.assertIn('tinyusb_driver_uninstall()', ctrl_src)
        self.assertTrue((ROOT/'components/tinyusb/idf_component.yml').exists())
        self.assertTrue((ROOT/'components/esp_tinyusb/idf_component.yml').exists())

    def test_launcher_icon_hit_area(self):
        style = (ROOT/'main/dark/app_launcher_data.hpp').read_text()
        self.assertIn('.size = gui::StyleSize::RECT_PERCENT(100, 70)', style)
        icpp = (ROOT/'components/brookesia_core/systems/phone/widgets/app_launcher/esp_brookesia_app_launcher_icon.cpp').read_text()
        ihpp = (ROOT/'components/brookesia_core/systems/phone/widgets/app_launcher/esp_brookesia_app_launcher_icon.hpp').read_text()
        self.assertIn('gui::LvObjSharedPtr _hit_obj;', ihpp)
        self.assertIn('hit_obj = ESP_BROOKESIA_LV_OBJ(obj, parent);', icpp)
        self.assertIn('_hit_obj = hit_obj;', icpp)
        self.assertIn('LV_OBJ_FLAG_IGNORE_LAYOUT', icpp)
        self.assertIn('LV_OBJ_FLAG_PRESS_LOCK', icpp)
        self.assertIn('lv_obj_get_content_coords', icpp)
        self.assertIn('lv_obj_update_layout(hit_obj.get());', icpp)
        self.assertIn('slot_index = lv_obj_get_child_count(parent) / 2;', icpp)
        self.assertIn('lv_obj_clear_flag(icon_image_obj.get(), LV_OBJ_FLAG_CLICKABLE)', icpp)
        self.assertIn('lv_obj_add_event_cb(hit_obj.get(), onIconTouchEventCallback, LV_EVENT_CLICKED, this)', icpp)
        self.assertIn('lv_obj_add_flag(_hit_obj.get(), LV_OBJ_FLAG_CLICKABLE)', icpp)
        self.assertIn('lv_obj_clear_flag(_hit_obj.get(), LV_OBJ_FLAG_CLICKABLE)', icpp)
        self.assertIn('icon->_icon_image_obj.get()', icpp)
        self.assertIn('onIconTouchEventCallback, LV_EVENT_PRESSING, this', icpp)
        self.assertIn('icon->_flags.is_dragged', icpp)
        self.assertIn('icon->_press_start_x', icpp)
        self.assertIn('icon->_press_start_y', icpp)
        self.assertNotIn('lv_event_stop_processing', icpp)
        self.assertNotIn('lv_indev_stop_processing', icpp)

    def test_sleep_display_path(self):
        src = (ROOT/'main/power.cpp').read_text()
        self.assertNotIn('esp_light_sleep_start', src)
        self.assertIn('esp_lv_adapter_pause(', src)
        self.assertIn('esp_lv_adapter_resume()', src)
        self.assertIn('lv_indev_enable(', src)
        self.assertIn('lv_indev_reset(', src)
        self.assertIn('enter_power_off()', src)
        self.assertIn('gpio_set_level(GPIO_NUM_2, 0)', src)
        self.assertIn('enter_power_off', src)
        self.assertNotIn('for (;;) vTaskDelay', src)
        self.assertIn('Standby on', src)
        self.assertIn('Standby off', src)

    def test_partition(self):
        import csv
        rows = [(r[0].strip(), int(r[3], 16), int(r[4], 16)) for r in csv.reader((ROOT/'partitions.csv').read_text().splitlines()) if r and not r[0].strip().startswith('#')]
        self.assertEqual(rows, [('nvs',0x9000,0x4000),('otadata',0xd000,0x2000),('phy_init',0xf000,0x1000),('factory',0x20000,0x650000),('ota_0',0x670000,0x400000),('assets',0xa70000,0x450000),('usb_tool',0xec0000,0x140000)])

    def test_bsp(self):
        source = BSP.read_text()
        self.assertNotIn('format_if_mount_failed = true', source)
        self.assertIn('return brightness;', source)
        self.assertIn('config->width = 1;', source)

    def test_apps(self):
        main = (ROOT/'main/main.cpp').read_text()
        for app in ['Settings','Photos','Qmi8658Ball','Music','SquarelineDemo']:
            self.assertIn(app+'::requestInstance(', main)
        self.assertNotIn('XiaozhiApp', main)
        self.assertIn('STYLESHEET_240_240_DARK', main)

    def test_no_writes(self):
        for base in [ROOT/'main', ROOT/'components/Settings', ROOT/'components/app_support']:
            for path in base.rglob('*.cpp'):
                # QQ Fav local cookie/mode persistence is isolated in qq_qr_login.cpp; never allow flash erase.
                if path.name != 'qq_qr_login.cpp':
                    self.assertNotRegex(path.read_text(),r'nvs_flash_erase|nvs_set_|nvs_commit|esp_ota_set_boot_partition|esp_partition_(write|erase)')
                else:
                    self.assertNotRegex(path.read_text(),r'nvs_flash_erase|esp_ota_set_boot_partition|esp_partition_(write|erase)')
                if path.name != 'usb_msc_ctrl.cpp':
                    self.assertNotIn('esp_restart(', path.read_text())

    def test_image(self):
        image = (ROOT/'build/desktop_power.bin').read_bytes()
        self.assertEqual(image[0], 0xe9)
        self.assertEqual(int.from_bytes(image[12:14], 'little'), 9)  # ESP32-S3
        self.assertLessEqual(len(image), 0x650000)
        self.assertEqual(hashlib.sha256(image[:-32]).digest(), image[-32:])
        self.assertLess((ROOT/'build/bootloader/bootloader.bin').stat().st_size, 0x8000)
        table = (ROOT/'build/partition_table/partition-table.bin').read_bytes()
        rows = [struct.unpack_from('<HBBII16sI',table,32*i) for i in range(7)]
        self.assertEqual([(label.rstrip(b'\0').decode(),offset,size) for _,_,_,offset,size,label,_ in rows], [
            ('nvs',0x9000,0x4000),('otadata',0xd000,0x2000),('phy_init',0xf000,0x1000),
            ('factory',0x20000,0x650000),('ota_0',0x670000,0x400000),('assets',0xa70000,0x450000),
            ('usb_tool',0xec0000,0x140000)])

    def test_config(self):
        config = (ROOT/'build/config/sdkconfig.h').read_text()
        self.assertNotRegex(config, r'#define CONFIG_(?:ESP_WIFI_NVS_ENABLED|ESP_PHY_CALIBRATION_AND_DATA_STORAGE|ESP_BROOKESIA_ENABLE_SERVICES|BSP_SD_FORMAT_ON_MOUNT_FAIL) ')
        self.assertIn('#define CONFIG_SPIRAM_MODE_OCT 1',config)
        self.assertNotIn('CONFIG_PM_SLP_SPIRAM_HALFSLEEP_ENABLED 1',config)
        self.assertIn('#define CONFIG_ESP_TASK_WDT_PANIC 1',config)

if __name__ == '__main__': unittest.main()
