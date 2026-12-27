# ESP32-S3-Touch-LCD-1.54 定制省电桌面

**独立源码构建，未刷机、未真机验收。** 本版安装 Settings、Music、Squareline、Photos、GravityBall 共 5 个应用，不是原厂 9 APP 完整镜像。没有 AIChats 入口，不替代小智固件。详见 [源码映射](docs/source-mapping.md) 和 [缺失与替代清单](docs/unported-apps.md)。

## 构建与检查（Windows / PowerShell）

在本目录执行，保留配套的 `sdkconfig`、`sdkconfig.defaults` 和 `dependencies.lock`。本机使用 EIM ESP-IDF v5.5.6、主机 Python（esptool 5.x）及 MinGW g++。本工程需要 IDF Component Manager；首次构建缺少包时需要联网。脚本只构建和检查，不连接串口。

```powershell
pwsh -NoProfile -File .\build.ps1
python tests/test_desktop.py -v
python -m esptool --chip esp32s3 image-info build/desktop_power.bin
```

**不要执行 IDF 自动打印的 `flash` / `write_flash` 命令，也不要使用 `flash_args`。** IDF 生成的通用命令还会写入普通引导、分区表和 otadata，不保留当前 USB 选择器逻辑。`build/desktop_power.bin` 是单独的 app 镜像，地址布局对应 `factory`，不是 `usb_tool`、`ota_0` 或合并整片固件。当前工作区禁止用缺失应用的新桌面覆盖现有原厂系统；本次没有提供或执行自动刷写。原厂备份与 `../factory-power/flash_factory.py --restore` 恢复路径保留。

## 电源与网络

> 2026-12-27 实测修订：**取消 CPU 轻睡眠（`esp_light_sleep_start`）**。在真机上轻睡眠唤醒出现过“背光亮但画面黑”，后续又发生 CPU/USB-JTAG 唤醒后无响应、Windows COM9 报错误 31、拔插 USB 无效只能拆电池断电。这块板电池自锁且没有独立复位键，CPU 睡眠一旦卡住没有软件自救路径。因此改为 CPU 保持运行的省电态。

- GPIO2 先拉高再保持。**长按 PWR 满 3 秒**拉低 GPIO2 释放电源自锁（拔掉 USB 时电池同步断电关机）。
- PWR 短按（松开时长 < 1.5 s）或连续 120 s 无输入进入省电态：**关背光（PWM=0）→ 取消扫描 → 停 WiFi → 暂停 LVGL 渲染**，CPU 与 USB-JTAG 保持供电运行，屏幕真黑、无重启。WiFi 停止报错时恢复亮度并取消进入。
- 省电态下短按 PWR 退出：恢复 LVGL → 整屏失效重绘 → 恢复原亮度 → 重启 WiFi 并连接已保存 AP。进入和唤醒都先等 PWR 松开再忽略 300 ms。
- 因为 CPU 不睡眠，COM9（USB-JTAG 辅助日志）在熄屏省电期间**不会消失**，随时可以串口读取 `Enter:` / `WiFi stop` / `Standby off` 日志或直接 esptool 刷机。
- 已开启 `CONFIG_ESP_TASK_WDT_PANIC=y`（超时 5 秒 panic 并自动重启），防止任务死锁无限挂死。
- NVS 只读加载已保存 STA（`nvs.net80211` 的 `sta.ssid` / `sta.pswd`），WiFi 与 PHY 校准 NVS 存储均关闭，不擦除、不写回密码。正常断线延迟 5 s 重试，`WiFi got IP` 才表示联网成功。

## 恢复原厂 9 应用

只要 COM9 在（本方案 CPU 不睡眠，COM9 一直在线），即可直接运行：

```powershell
# 恢复纯净原厂 01_factory
python ../factory-power/flash_factory.py --restore
# 若设备停在 USB 选择器，连接后也可用 esptool 仅写 0x20000（--after watchdog_reset）
```

## 本次离线结果

| 检查 | 结果 |
|---|---|
| ESP-IDF v5.5.6 / ESP32-S3 | `desktop_power.bin` 3,319,472 字节（`0x32A6B0`），占 `0x650000` 的 50.15%，剩余 3,299,664 字节 |
| 整文件 SHA256 | `3d9a8f2a7678e59bcc20142fdee81a45423f7ea0eb3a3b038a2ba3ed32db884a`（本次构建；重新编译时间变化可能改变哈希） |
| esptool | ESP32-S3，checksum `0xa9` 与镜像内 validation hash 均 valid |
| ELF / nm | 5 个 `run()` 及轻睡、WiFi 启停/连接符号已链接；未发现 `nvs_flash_erase`、`esp_ota_set_boot_partition` 定义 |
| 七分区表 | 源 CSV 和生成的二进制保持七分区布局一致。IDF 会提示小容量 `usb_tool` 装不下桌面，这是检查所有 app 槽的警告，不能将桌面放进该槽。 |
| 引导与原厂备份 | 本工程普通 bootloader 21,936 字节，**不用它替换现有引导**。原厂 `orig_factory_app.bin` 5,544,321 字节，SHA256 与工作区规定一致；`original_boot_ptable.bin` 大小 0x9000、首字节 0xE9。 |
| 测试边界 | `tests/policy.cpp` 运行真实按键策略；`tests/flow.cpp` 用主机替身调用真实 `power.cpp`，检查时序、只读配置、错误降级和重连。另有源码、配置、镜像与布局检查。以上均不代表设备上已运行。 |

## 待真机验收（全部未实测）

1. 短按 PWR：背光熄灭、屏幕黑，串口有 `Enter: PWR` / `Standby on` 与 `WiFi stop: ESP_OK`，COM9 仍在。
2. 再短按 PWR：原页面恢复显示（不黑屏、不重启），亮度恢复，WiFi 重连并出现 `WiFi got IP`。
3. 连续 120 秒无操作自动进入同一省电态；在约 110 秒触屏或按 `+`/`BOOT` 应重新计时。
4. 长按 PWR 3 秒：日志 `PWR held 3s`，拔掉 USB 后电池断电关机；再接 USB 冷启动恢复。
5. 5 个应用的点击、滑动、图片、重力方向、BOOT 校准、MP3 外放实测。


## 省电功能真机验证记录（2026-12-27，最终版固件 SHA256 `2dde9926...274ee3`）

**已在真机通过（完整日志见 `standby2_test.log`）：**
- **120 秒无操作自动省电**：`I (121851) Enter: idle 120s` → `Backlight off` → `WiFi stop: ESP_OK` → `Standby on`。持续 **124 秒**熄屏期间零 WiFi 重启/重连日志、CPU 持续运行（时间戳无回退，未发生重启）。
- **PWR 退出自动省电**：`I (245976) Standby off: brightness=100%` → `WiFi start: ESP_OK` → `WiFi connect request: ESP_OK` → `connected with yc_wifi` → 1.2 s 后 `WiFi got IP`（`192.168.101.44`），原桌面直接恢复。
- **PWR 短按进入 + PWR 短按唤醒**：`I (248605) Enter: PWR` → `Standby on`（248672）→ 熄屏保持 4.4 s 期间无任何 WiFi 活动 → 再按 PWR 触发 `I (253049) Standby off: brightness=100%` → `WiFi start` / `WiFi connect request`。
- **串口全程在线**：熄屏省电和唤醒全过程 COM9 保持枚举与读日志，验证了“CPU 不睡眠则无 USB-JTAG 挂死路径”的设计取舍。
- 用户现场反馈：按键后屏幕恢复正常。

**尚未实测 / 待跟进：**
- 长按 PWR 3 秒拉低 GPIO2 真关机（代码与主机测试已过，未在板子上按 3 秒实测）。
- 本轮曾出现 WiFi 关联 AP 偶发超时与 `bcn_timeout`（每次间隔 5s 自动重试，最终均能连上拿到同一 IP），属路由器侧/射频环境因素，非省电状态机问题，但断电重连稳定性可持续观察。
- TF 卡挂载在之前的异常断电后连续几次启动报 `sdmmc_init_ocr ... 0x107`（`ESP_ERR_TIMEOUT`）；由于旧版轻睡眠死机时需拆电池才复位过卡/板，待下一次干净断电（可用长按 PWR 3 秒或拔电池后不再发生轻睡眠）后复查是否恢复 `ESP_OK`。
- 5 个应用的深度交互（MP3 外放、JPEG 图片显示、重力方向、Settings 滑条与扫描）未逐一真机验收。


## 长按 PWR 关机修复与实测（2026-12-27）

- **根因**：旧 `power_off()` 拉低 GPIO2 后进入 `for(;;) vTaskDelay(1000)` 死循环。插着 USB 时主板由 VBUS 供电不会掉电，屏幕保持点亮而 `power_task` 永久卡死，后续任何按键均无响应（后续 5s 长按 0 日志即为佐证）。
- **修复**：长按 3 秒改为 `enter_power_off()`：关背光 → 取消扫描 → 停 WiFi → `gpio_hold_dis` 后拉低 GPIO2 并打印回读电平，随后正常任务循环仍可响应短按。电池供电下 VSYS 直接失电真关机；插着 USB 时屏幕熄灭、电池自锁已释放（此时拔 USB 立即彻底断电），短按 PWR 调用 `exit_power_off()` 重新吸合 GPIO2、恢复亮度与 WiFi，不死锁。另在启动日志输出 `Reset reason` 并开启任务看门狗 5s panic 重启（`CONFIG_ESP_TASK_WDT_PANIC=y`）。
- **真机实测通过**（日志 `poff_test.log`，用户确认符合预期）：
  - 长按 4~5s：`Power off WiFi stop: ESP_OK` → `Power off: GPIO2=0 (latch released; ...)`，屏幕熄灭；
  - 再短按 PWR：`Power resumed on USB power`（后一行即时 `GPIO2=0` 仅为输入寄存器回读时序显示，实际 GPIO2 已恢复高电平自锁）→ `WiFi start` / `WiFi connect request` → `connected with yc_wifi` → `WiFi got IP`（`192.168.101.44`）。
  - COM9 已释放所有监听句柄，可直接用于后续刷机。


## USB MSC 文件传输与 `usb-mode` 合并说明（2026-12-27）

- `usb-mode` 的 U 盘功能已直接整合进本工程源码，原 `usb-mode/` 文件夹已删除。
- 桌面第二页新增 `USB MSC` 图标：点击后在后台任务中先卸载 ESP 侧 FATFS（`bsp_sdcard_unmount`），再以 1-bit SDMMC（16/15/17）初始化原始卡并启动 TinyUSB MSC，Windows 识别为可移动磁盘 `ESP32-S3 TF Card`（VID `303A` / PID `4002`）。进入 U 盘时 USB-JTAG（COM9）被 U 盘占用而暂时消失，属正常现象。
- `usb_msc_ctrl.cpp` 强制 `do_not_format=true` 与 `format_if_mount_failed=false`，`sdmmc_card_init` 首次超时做一次 200ms 有界重试。失败不会卡死：屏幕显示错误码与退出按钮。
- 退出方式：屏幕 `Exit to Desktop` 按钮或短按 PWR（触发一次 `request_exit` 任务），先 `tinyusb_driver_uninstall()` 断开 USB，再写入一次性 RTC `FORCE_FACTORY` 并重启回桌面（不弹 USB 选择器），重启后 FATFS 重新干净挂载。真机 U 盘读写与退出已由用户验收通过。
- `components/tinyusb`（本地版本 0.21.0）与 `components/esp_tinyusb`（2.4.0）复制自原 `usb-mode`，构建无需单独下载 tinyusb。
- `usb_tool_legacy/` 归档原独立 `usb_tool` 选择器的完整源码与 `sdkconfig`（仅归档备查，不参与 `desktop-power` 构建）。
- `backup/` 内含原厂纯净备份、NVS 控制区备份，以及当前 `0x0` 引导钩子二进制 `usb_hook_bootloader.bin`、`usb_tool` 预编译镜像 `usb_mode_tool.bin` 和分区表二进制。`usb_boot_hook/` 保存该引导钩子源码。`../factory-power/flash_factory.py` 已从本 `backup/` 读取原厂镜像恢复。
