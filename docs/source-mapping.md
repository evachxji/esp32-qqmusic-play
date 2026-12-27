# 源码映射与构建基线

这是 **ESP32-S3 1.54 英寸的独立源码桌面**，不是对原厂 `01_factory` 的字节复刻。主工程保留 S3 的 Brookesia Phone、Squareline、BSP 和深色样式。应用状态见 [未移植清单](unported-apps.md)。

## 直接使用或对照的仓库

| 仓库 | commit SHA | 缓存与取用范围 |
|---|---|---|
| [waveshareteam/ESP32-S3-Touch-LCD-1.54](https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.54/tree/cf676aa6351b7580c79f6d50a1a296a68e149273) | `cf676aa6351b7580c79f6d50a1a296a68e149273` | 复用 `%TEMP%/ESP32-S3-Touch-LCD-1.54` 的干净 Git 缓存。复制 `examples/ESP32-S3-Touch-LCD-1.54-demo/ESP-IDF-5.5.1/06_esp-brookesia`；同级 `01_factory/components/esp_bsp/` 仅对照 QMI、音频、SD。 |
| [waveshareteam/ESP32-C5-Touch-LCD-2.8](https://github.com/waveshareteam/ESP32-C5-Touch-LCD-2.8/tree/0196dcb7e601d6faa1c33785a71f6b0c35b532e6) | `0196dcb7e601d6faa1c33785a71f6b0c35b532e6` | `../third_party/C5`，`examples/factory` 稀疏检出，52 个文件按 Git blob ID 校验。主 donor。 |
| [waveshareteam/ESP32-C6-Touch-LCD-2.8](https://github.com/waveshareteam/ESP32-C6-Touch-LCD-2.8/tree/83640b2ccd5521ccd3916cea898526340dfda0f8) | `83640b2ccd5521ccd3916cea898526340dfda0f8` | `../third_party/C6`，同路径 49 个文件按 Git blob ID 校验。仅对照：没有 Photos，AIChats、Music 与 C5 对应子树相同。 |
| [espressif/esp-idf](https://github.com/espressif/esp-idf/tree/880a203ae603d08a94d06aa01e0d6761958e5e9e) | `880a203ae603d08a94d06aa01e0d6761958e5e9e` | 本机 EIM v5.5.6，Xtensa ESP32-S3，不使用 C5/C6 的 RISC-V 产物。 |

## 工程差异

- `main/main.cpp`：沿用 S3 `STYLESHEET_240_240_DARK` 和注册表；参考 C5 `examples/factory/main/main.cpp` 的单例安装方式，显式安装 5 项，判断 `installApp()` 返回值 `>=0`（ID 0 也有效）。移除示例启动时改 otadata 和 NVS 异常擦除路径。C5 根 CMake 固定 `esp32c5`，其 main 依赖整套音频、网络和小智组件，未移入。保留 S3 BSP 和引脚。禁用未使用的 GMF、Coze、动画、存储服务等依赖。
- `components/esp32_s3_touch_lcd_1_54`：ST7789 SPI mode 3 / 40 MHz，CST816S 和 QMI 共用 SCL41/SDA42。GPIO46 LEDC 10 bit；原示例 setter 保存的是 0–100，getter 却再次乘 100 除 255，现按实际百分比返回且只在更新成功后记值。SDMMC 1-bit 16/15/17，开内部上拉；挂载失败不格式化。启动仅挂载一次，照片/音乐只读，未启用 MSC。
- `components/app_support/`：C5 的控件和文件扫描。各单例工作任务接收启动通知，退出通过任务代号取消，避免在 LVGL 回调循环等任务结束。Photos 的 3 个解码槽在首次打开后保留复用，避免异步关闭时释放正在写入的像素；显示缓冲在关闭时释放。
- `components/Qmi8658Ball/`：C5 `Qmi8658Ball.cpp`、头和图标；重排底部控件，改用 S3 `bsp_i2c_get_handle()`，按 `01_factory/.../bsp_qmi8658.c` 寄存器定义读 0x6B 加速度，BOOT 触发重校准。沿用 C5 轴向映射，方向未实测。
- `components/Photos/`：C5 `Photos.cpp` + `app_support/media_files.c`，`/sdcard/photo`，JPG/JPEG，`esp_new_jpeg` RGB565 等比适配，左右划切换。沿用输入 1 MiB、解码缓冲 4 MiB 上限，超限或坏图显示提示。
- `components/Settings/`：C5 `Settings.cpp` 和 `service/settings_service.cpp`，240×240 下各子页正文可滚动。替换 C5 `wifi_manager`、音频会话及 SD 状态调用。保留亮度、Music 音量、异步 WiFi 扫描（最多 24 条）、SD 容量、关于。无热点配网/改密码；亮度、音量仅存 RAM。未移入 C5 的 CJK 字库，中文 SSID、曲名显示可能不全。
- `components/Music/`：C5 `Music.cpp`、`service/music_file.c`、图标和封面，`/sdcard/music` MP3；用 S3 版 `esp_audio_codec` 解码、混为单声道，`bsp_audio_codec_speaker_init()` + `esp_codec_dev` 驱动 ES8311。MCLK8/BCLK9/LRCK10/DOUT12、功放 GPIO7；不启用 ES7210 录音。仅采用变体，不能据此推断原版同源。
- `main/power.cpp`、`main/power_policy.hpp`：本工程新实现；没有复制 `factory-power` 的地址或二进制补丁。`partitions.csv` 保持真机七分区布局（含 `usb_tool`），不是 S3 示例的旧表。2026-12-27 起 `usb-mode` 的 TinyUSB MSC 已直接整合进本工程，本地 `tinyusb`（commit `ab2826e0a23c14545e82aba1f3d4c68828937d91`，v0.21.0）与 `esp_tinyusb`（v2.4.0）复制自原 `usb-mode/components/`。

## 组件注册表包

由 IDF Component Manager 下载到 `managed_components/`，不是额外的 Git 克隆。完整版本和包哈希见 `dependencies.lock`。下表仅列清单自带的来源，未声明的 SHA 不猜测。

| 组件 | 版本 | 仓库 | 清单中的 commit SHA |
|---|---|---|---|
| espressif/button | 4.2.3 | espressif/esp-iot-solution | `be7379fd47a5c787ae50b3a0d6ce6d585ef65045` |
| espressif/cmake_utilities | 0.5.3 | espressif/esp-iot-solution | `未声明，见锁文件包哈希` |
| espressif/esp-boost | 0.3.1 | espressif/esp-boost | `392e019e9efe6443c142fd902a93fc875d62f009` |
| espressif/esp-lib-utils | 0.3.0 | esp-arduino-libs/esp-lib-utils | `32beb39cadbadd034451d131015f696fe39aafe6` |
| espressif/esp_audio_codec | 2.4.1 | espressif/esp-adf-libs | `4d5cbe02f59fb45e40112d63317a8ddd00019cd4` |
| espressif/esp_codec_dev | 1.5.11 | espressif/esp-adf | `73befa9ebffdd6e5065b7145329f115910e13ab5` |
| espressif/esp_io_expander | 1.2.1 | espressif/esp-bsp | `eb76dc6ecf21ccc4ee7ee58bfea3d3d31fa090cf` |
| espressif/esp_io_expander_tca9554 | 2.0.3 | espressif/esp-bsp | `53f6127ba3a1dd80fbdf9a76b759ccd1a8dc0101` |
| espressif/esp_lcd_touch | 1.2.1 | espressif/esp-bsp | `c927778a85eed239dd403c1719d4f543ad56e693` |
| espressif/esp_lcd_touch_cst816s | 1.1.2 | espressif/esp-bsp | `684b63a9e3dc7ba7445a031d9e598fea2457f664` |
| espressif/esp_lv_decoder | 0.3.5 | espressif/esp-iot-solution | `66cfc37bc71774d88d878a3a4f124d25ffc5afc6` |
| espressif/esp_lv_fs | 1.0.1 | espressif/esp-iot-solution | `0b6ecf833bd19dad2577c40657e4516bce09fe47` |
| espressif/esp_lvgl_adapter | 0.3.2 | espressif/esp-iot-solution | `40106e7fdcf95e54607b4c7ecfc9b5ecb4e78de4` |
| espressif/esp_mmap_assets | 2.0.1 | espressif/esp-iot-solution | `5d75f3f0dc499d9ed4b69284a3741187c2b75a70` |
| espressif/esp_new_jpeg | 0.6.1 | espressif/esp-adf-libs | `35c37e1656db36dbf13b9aee8064d1b59f482f6c` |
| espressif/freetype | 2.15.0 | espressif/idf-extra-components | `2c7677dbf9491e708dd29727191717f677f2ccb0` |
| espressif/knob | 1.1.0 | espressif/esp-iot-solution | `5f9cb98ae4d0e8153c4b4d1accf471214e5b6fe8` |
| espressif/libpng | 1.6.59~1 | espressif/idf-extra-components | `2c7677dbf9491e708dd29727191717f677f2ccb0` |
| espressif/zlib | 1.4.0 | espressif/idf-extra-components | `2c7677dbf9491e708dd29727191717f677f2ccb0` |
| lvgl/lvgl | 9.5.0 | lvgl/lvgl | `85aa60d18b3d5e5588d7b247abf90198f07c8a63` |
