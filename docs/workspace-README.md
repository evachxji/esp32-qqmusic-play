# ESP32-S3-Touch-LCD-1.54 设备说明与当前固件状态

本工作区记录微雪 **ESP32-S3-Touch-LCD-1.54** 开发板的硬件资料、出厂软件行为，以及当前已刷入的 **「USB 模式选择 + TF 卡 U 盘模式」固件级功能** 的状态与恢复方式。

> **最新状态（2026-12-27 刷入并实测）**：`0x20000` 当前为新源码编译桌面 `desktop-power`（5 个应用：Settings、Music、Squareline、Photos、GravityBall，非原厂 9 APP）。经实测发现轻睡眠会导致唤醒黑屏与 USB-JTAG/系统挂死需拆电池断电，已改为**不关 CPU 的省电态**（关背光 PWM=0 + 停 WiFi，LVGL 保持运行）：PWR 短按与 120 秒自动省电进入、PWR 再按恢复亮度与原页面并重连 WiFi 均已在真机日志验证，COM9 全程在线。另含长按 PWR 3 秒拉低 GPIO2 关机已真机实测与任务看门狗 5s panic 自重启。`ota_0`、`assets`、`nvs`、bootloader 与分区表未动。当前待查：TF 卡挂载在异常断电后的几次启动报 `ESP_ERR_TIMEOUT`（SD OCR 超时）。恢复纯净原厂：`python factory-power/flash_factory.py --restore`。

---

## 0. 工作区目录作用一览

| 目录 | 作用 | 当前状态 |
| --- | --- | --- |
| `desktop-power/` | **整合版源码固件工程**（当前刷在 `factory` 分区 `0x20000`）。由微雪 1.54 公开桌面 + C5 移植应用 + 自研省电 + **整合原 `usb-mode` 的 TinyUSB U 盘模式**组成（原 `usb-mode` 文件夹已并入此目录并删除）。内含 6 个桌面入口：Settings、Music、Squareline、Photos、GravityBall、`USB MSC`（U 盘文件传输，非原厂 9 APP）。还集中保存 `backup/`（原厂纯净备份与 USB 引导/选择器归档镜像）、`scripts/`、`usb_boot_hook/`（当前 `0x0` 引导钩子源码）。 | 已刷入并实测省电与 U 盘切换；详见 `desktop-power/README.md` |
| `factory-power/` | **原厂二进制省电补丁与恢复工具**：在不重编源码的前提下给原 `01_factory` 打二进制补丁，并提供一键刷回纯净原厂的 `flash_factory.py --restore`。 | 用于恢复原系统，是 `desktop-power` 的回滚兜底 |
| `third_party/` | 第三方 donor 仓库本地缓存（C5/C6 `ESP32-C*-Touch-LCD-2.8` 稀疏检出，供核对应用源码）。具体 commit SHA 见 `desktop-power/docs/source-mapping.md`。 | 仅作源码对照与缓存，不参与日常刷机 |

### `desktop-power/` 内部关键位置

- `main/main.cpp`：桌面入口、5 个应用安装、`STYLESHEET_240_240_DARK` 样式。
- `main/power.cpp` 与 `main/power_policy.hpp`：PWR 短按熄屏省电、120 秒自动省电、按键去抖唤醒、长按 3 秒释放 GPIO2 自锁、WiFi 关闭与只读 NVS 重连。
- `components/`：`brookesia_core`、S3 `esp32_s3_touch_lcd_1_54` BSP，以及从 C5 移植并适配的 `Settings`、`Music`、`Photos`、`Qmi8658Ball`、`app_support`。
- `usb_msc_ctrl.cpp` / `usb_msc_app.cpp`：整合自 `usb-mode` 的 TinyUSB MSC U 盘模式，桌面 `USB MSC` 图标点击进入，屏幕按钮或短按 PWR 退出回桌面（禁止格式化、切换前先卸载 ESP 侧 FATFS）。
- `backup/`：原厂纯净备份（factory、ota_0、NVS 控制区、原始 bootloader+分区表）与当前 `0x0` 引导钩子 bootloader 二进制、`usb_tool` 预编译镜像。
- `partitions.csv`：七分区布局表（含 `usb_tool` 偏移，不能用微雪示例旧表覆盖）。
- `build/desktop_power.bin`：编译产物（对应 `0x20000`）。**注意它配套的 `build/bootloader` 是普通 IDF 引导（没有 USB 选择钩子），刷机时严禁连带写入 `0x0` bootloader；只写 `0x20000`。** 推荐使用 `pwsh -NoProfile -File desktop-power/build.ps1` 仅构建并检查。

---

## 1. 设备基本信息

| 项目 | 内容 |
| --- | --- |
| 板卡型号 | 微雪 **ESP32-S3-Touch-LCD-1.54**（触摸版 1.54 寸小方屏） |
| 主控 SoC | ESP32-S3R8（双核 Xtensa LX7 @ 240MHz，内置 8MB Octal PSRAM） |
| 片外 Flash | 16MB SPI Flash（分区表偏移 `0x8000`） |
| 屏幕 | 1.54 英寸 240×240 IPS LCD，控制器按 **ST7789** 初始化（SPI mode 3、40MHz、RGB565、`invert_color=true`） |
| 触摸 | 电容触摸 **CST816S**，I2C 7 位地址 `0x15`（启动日志 `CST816S: IC id: 182`） |
| 音频 | ES8311 Codec + ES7210 双麦 ADC，NS4150B 功放（板载双麦克风；外放需接 SPK 扬声器） |
| 传感器/外设 | QMI8658 六轴 IMU、PCF85063A RTC、TF 卡槽（SDMMC 1-bit，非 SPI 模式） |
| USB 接口 | Type-C，直连 ESP32-S3 原生 USB（GPIO19 D- / GPIO20 D+），无外部 USB 转串口芯片；USB-JTAG 与 USB-OTG 共用 GPIO19/20 |
| 设备 MAC / 序列 | `c4:9e:7e:1c:55:e4` |
| 当前串口（USB-JTAG） | COM 号会随枚举变化（出现过 `COM9`），硬件 VID/PID 为 `303A:1001`；脚本请按 VID/PID 自动识别，勿硬编码 COM 号 |

---

## 2. 硬件引脚与按键定义（依据官方原理图核对）

原理图已归档：[`desktop-power/docs/ESP32-S3-Touch-LCD-1.54-Schematic.pdf`](desktop-power/docs/ESP32-S3-Touch-LCD-1.54-Schematic.pdf)。

### 实体按键（不是想象中的 RESET / 音量组合键，不同系统下职责不同）

板子只有 3 个实体按键，电路图上名称与 GPIO 如下：

| 电路图网络名 | GPIO | 常见丝印/称呼 | 在原厂 `01_factory` 普通 APP 中 | 在小智 AI（`ota_0`）中 | 在自定义 USB 选择器中 |
| --- | --- | --- | --- | --- | --- |
| `KEY_MINUS` | GPIO0 | BOOT / `-` 键 | 基本闲置（`GravityBall` 内按一下重校准） | **单击音量 -10**，长按静音 0，双击切回 `factory`（设备固件二进制实测行为） | 确认当前高亮按钮 |
| `KEY_PLUS` | GPIO4 | `+` 键 | 默认无绑定（不调音量） | **单击音量 +10**，长按音量 100 | 确认当前高亮按钮；开机按住可强制进选择器 |
| `KEY_PWR` | GPIO5 | `PWR` 键 | 单击关背光+停 WiFi（再按/触屏唤醒，120 秒无操作自动进入；已刷入，功能待实测），长按关机（软件拉低 `GPIO2` 释放电池自锁） | 首次松开后注册内层回调：短按切换对话、长按关机、双击调背光、三击进配网 | 短按切换高亮；在 U 盘模式下短按直接退出回桌面 |

### 其他关键 GPIO

| 功能 | GPIO | 说明 |
| --- | --- | --- |
| 电源自锁 `BAT_EN` | GPIO2 | 拉高保持电池供电路径（开机后固件需先拉高；原厂长按 PWR 关机即拉低它） |
| 电池电压 `BAT_ADC` | GPIO1 | VBAT 经 200K / 100K 电阻分压采样（约 1/3 电压） |
| 充电状态 `CHG_STAT` | GPIO3 | 接充电 IC ETA6098 的 STAT 脚（开漏状态，非稳定 VBUS 有无指示） |
| TF 卡 1-bit SDMMC | CLK=GPIO16, CMD=GPIO15, D0=GPIO17 | 挂载点 `/sdcard`；`d1~d3` 不接（GPIO18/13/14 虽标注 D1~D3 但 BSP 1-bit 模式置 `NC`） |
| LCD SPI | CS=21, SCLK=38, MOSI(DIN)=39, RST=40, DC=45, BL=46 | BL(GPIO46) 高电平点亮背光；SPI2_HOST |
| 共享 I2C 总线 | SCL=GPIO41, SDA=GPIO42 | 触摸（`TP_RST=47`, `TP_INT=48`）、Codec、IMU、RTC 共用此总线 |
| 原厂日志 UART0 | TX=GPIO43, RX=GPIO44 | 原厂应用主控制台在 GPIO43/44（115200 下 USB-JTAG 也可见部分日志） |

> **关于“音量键”**：音量加减是小智 AI（`ota_0`）固件里的功能；在原厂桌面 / Music 里物理 `+` 和 `BOOT` 本就不调音量（用屏幕滑条或 `Settings → Sound`）。

---

## 3. Flash 分区与固件布局（16MB）

当前 `partitions.csv` 以**真机原分区偏移/大小为基准**，只在最顶部空闲区追加第 7 项 `usb_tool`：

| 序号 | Label | Type / SubType | Offset | Size | 状态说明 |
| --- | --- | --- | --- | --- | --- |
| 0 | `nvs` | data / nvs | `0x009000` | `0x4000` | **未改动**（WiFi 密码、原配置保留） |
| 1 | `otadata` | data / ota | `0x00D000` | `0x2000` | 由引导/选择器按启动目标写入（全 `0xFF` = 启动 `factory`） |
| 2 | `phy_init` | data / phy | `0x00F000` | `0x1000` | 未改动 |
| 3 | `factory` | app / factory | `0x020000` | `0x650000` | **当前为 `desktop-power` 新桌面（已刷入）**；纯净原固件 `01_factory` 在 `desktop-power/backup/orig_factory_app.bin` 完整备份 |
| 4 | `ota_0` | app / ota_0 | `0x670000` | `0x400000` | **小智 AI v2.0.5 完整保留，整 4MB 哈希验证一致** |
| 5 | `assets` | data / spiffs | `0xA70000` | `0x450000` | 未改动（注意：微雪 git 示例里的 `partitions.csv` 是旧值 `0x550000`，与真机不符，勿套用） |
| 6 | `usb_tool` | app / ota_1 (`0x11`) | `0xEC0000` | `0x140000`（1.25MB） | **新增**：自定义 USB 模式选择器 + U 盘程序 |

### 原厂两个系统的信息

- **`factory`（`01_factory`）**：
  - ESP-IDF v5.5.2，编译于 2026-03-19，ELF SHA256 `e074b8f5266b1d70e4b18368b395f52304376cf77db324458f17e08d2f92620a`。
  - 界面框架 ESP-Brookesia Phone 0.6.0 + LVGL 9.3+。
  - 桌面共 5 页 9 个图标：`AIChats`、`Settings`、`Music`、`Squareline`、`Photos`、`VideoPlayer`、`mic analyzer`、`EBook`、`GravityBall`。
  - 回桌面手势：从屏幕最下沿（底部约 10px）快速上滑 >20px、<0.8s 松手；底部上滑停顿（≥0.8s）进多任务。
  - `AIChats`：写 `otadata` 指向 `ota_0` 并重启进小智；从小智**双击 BOOT**（写回 `factory` 并重启）返回桌面。
- **`ota_0`（小智 AI）**：
  - `xiaozhi` v2.0.5，编译于 2026-03-12。音量键 `+`（GPIO4）加音量、BOOT（GPIO0）减音量。
  - 提醒：小智音量键回调开机即注册（源码核实），无需先按 PWR；测试时按屏幕弹出的 `VOLUME X` 通知判断最直观。
  - **公开源码限制**：微雪公开仓库 `06_esp-brookesia` 只包含 Squareline 演示，原厂 8 个核心 APP（`AIChats`、`App_Music`、`Settings`、`Photos`、`EBook`、`SpecAnalyzer`、`VideoPlayer`、`Qmi8658Ball`）源码未公开。直接重编原版 `06_esp-brookesia` 替换 `factory` 只会得到 Squareline 一个 APP（本工程 `desktop-power` 已额外移植部分公开应用，但仍只有 5 个，非原厂完整替代）。

---

## 4. 自定义 USB 模式选择功能说明

USB U 盘功能已直接整合进 `desktop-power`（桌面第二页 `USB MSC` 图标）。同时 Flash 中 `0xEC0000` 的 `usb_tool` 分区和 `0x0` 的引导钩子未改动（冷上电插电脑 USB 仍弹 USB 选择器；相关源码与预编译镜像已归档在 `desktop-power/usb_boot_hook/` 和 `desktop-power/backup/`）。

### 触发与交互逻辑

1. **自动触发**：设备**冷启动（上电）且 USB 连接的是电脑数据主机**时，二级 bootloader 的 `bootloader_after_init` 钩子在约 15ms 内检测到 USB SOF 帧（充电宝/充电头/纯充电线不发 SOF）→ 写入指向 `usb_tool` 的 `otadata` → 进入选择界面。
2. **不触发**：电池供电、充电宝供电、纯充电线、或非 `otadata` 默认状态 → 直接启动原 `factory`。
3. **手动强制进入**：重启/上电时**按住 `+` 键**（GPIO4）→ 强制进选择器。
4. **选择界面**：标题「USB 连接模式」，两个无小字按钮「仅充电」「传输文件」（`PWR` 切换、`+`/`BOOT` 确认，或触屏点按）：
   - **仅充电**：设置 `otadata=factory` + 写一次性 RTC 标志 `FORCE_FACTORY` → `esp_restart()` → 钩子消费标志后直达原桌面，不循环弹窗。
   - **传输文件**：将 TF 卡原始块设备交给 TinyUSB MSC（不在 ESP 侧挂载 FATFS，防止与电脑并发读写冲突），Windows 识别为可移动磁盘。
5. **U 盘模式界面**：仅显示顶部标题「传输文件」和底部红色按钮「退出返回桌面」。
   - 先**在电脑托盘安全弹出 U 盘** → 点屏幕按钮或按 `PWR` → 卸载 TinyUSB、写 `otadata=factory` + RTC `FORCE_FACTORY` 标志 → 重启回原桌面。
   - `usb_tool` 每次启动第一时间也会把 `otadata` 重置回 factory，确保异常断电后默认回原系统。

### TF 卡读写规范（原厂 APP 兼容要点）

- 文件系统：**FAT32**（当前 TF 卡为约 62.5GB 容量的卡，FAT32 正常）。
- 根目录已建好 4 个文件夹（并已拷入官方示例素材验证哈希）：
  - `music/`：MP3（Music 用）
  - `photo/`：JPG（Photos 用）
  - `video/`：MJPEG AVI（VideoPlayer 用）
  - `fiction/`：TXT（EBook 用）
- 命名：**FAT 长文件名已关闭**，请用 **8.3 短文件名 + 小写扩展名**（如 `PHOTO1.JPG`、`BGM1.MP3`）。
- 除用本功能的「传输文件」模式经 USB 拷文件外，也可用**读卡器**插电脑直接拷。

### 已知非故障现象

- 从「仅充电」或「退出 U 盘」经 `esp_restart()` 进入原厂桌面后，原厂固件把控制台切回 GPIO43/44，Windows 的 COM9 可能暂时消失；**不影响桌面、触屏、WiFi**。下次冷上电 USB-JTAG 会重新枚举出串口。
- 板内接有电池且有 `GPIO2` 自锁：**只拔插 USB 线不一定让芯片断电复位**（需同时断开电池或长按 PWR 走原厂软件关机）。若黑屏但电脑里还挂着 USB 设备，说明芯片并未断电。

---

## 5. 验证状态汇总

### `desktop-power` 定制省电桌面（当前 `0x20000`）
- 详见 `desktop-power/README.md` 末尾真机记录（串口日志留存于 `desktop-power/standby2_test.log` 与 `desktop-power/poff_test.log`）。
- 已真机验证：PWR 短按熄屏停 WiFi、PWR 再按恢复亮度/原页面并自动重连 WiFi、120 秒无操作自动省电、长按 3~5 秒拉低 GPIO2 省电关机/释放电池自锁（插 USB 时黑屏可短按唤醒，电池供电时直接断电）。
- 未逐一验收：5 个应用内的深度交互；TF 卡挂载超时与路由器偶发关联超时见顶部待查说明。

### 已真机验证通过
- `factory` 分区（5,544,324B）和 `ota_0` 整 4MB 分区刷机后与原始备份 `verify-flash` **SHA256 digest 完全一致**。
- 新分区表 7 项偏移/大小与预期一致；`bootloader.bin` 约 22.6KB（远小于 `0x8000` 上限）；`usb_mode_tool.bin` 约 328KB（远小于 `0x140000` 上限）。
- 插电脑 USB 数据线冷启动：SOF 主机检测（`hits=3`）成功，自动进入 `usb_tool` 选择器。
- 触屏点按「仅充电」→ 回到原厂桌面。
- 点「传输文件」→ Windows 识别出 `E:` 盘（FAT32，约 62.5GB），4 个目录齐全，电脑端写入/读取/删除探针成功；拷入 15 个官方示例文件并 SHA256 全部一致；`Photos` 能显示拷入图片。
- 新 UI（无按钮小字、U 盘页仅标题+按钮、`U` 字母完整显示）及退出回桌面均通过用户实测。
- 已针对“新增 `ota_1` 后 OTA 序列号取模映射变化”将 bootloader 槽位判断改为按分区表动态计算 `(ota_seq - 1) % app_count`（最新 `bootloader.bin` 已写入 `0x0` 并通过哈希校验）。

### 原厂省电补丁验证状态
- 已完成：补丁基线哈希核验、10 项构建回归、esptool checksum/SHA256 校验、`0x20000` 单独刷写与读回 digest 校验。
- 已完成：原厂加载日志确认新增 IROM 段 `0x42209968` 成功 `map`，原厂 6 段保持原布局。
- **未实测**：PWR 单击熄屏/唤醒、触屏与 `+`/BOOT 唤醒、WiFi 断开与重连、120 秒自动省电、长按关机回归。
- 构建与恢复脚本：`factory-power/`；恢复命令 `python factory-power/flash_factory.py --restore`。

### 未实测 / 待用户反馈
- `AIChats` 切换到小智再返回的完整往返（代码上 `other_ota` 分支对非 `usb_tool` 槽位不做干预，但未整机往返实测）。
- 小智 AI 首次配网/账号激活流程。
- 用户曾反馈“`+` 和 BOOT 音量键失效”：已澄清各系统按键差异并完成上述槽位映射加固；用户具体测试场景与小智界面音量通知实测结果**待用户反馈**。

---

## 6. 构建产物、备份与恢复

已归档到 `desktop-power/backup/` 的 USB 组件镜像（SHA256）：
- `usb_hook_bootloader.bin`（`23200` 字节，Flash `0x0` 当前使用的带 USB 检测钩子引导）：`e300f983197465e6ae6d45c31a1397d3c4bc2c356fa3d3fcf6bb11dd2a21a077`
- `usb_mode_tool.bin`（`962672` 字节，`usb_tool` 选择器预编译镜像）：`1f3832e149e421a362122fb8bf79e592d4020601ca6b7736c05884ad402bc39d`

纯净原厂备份（位于 `desktop-power/backup/`）：
- `original_boot_ptable.bin`：原二级 bootloader + 原分区表（`0x0..0x9000`，36,864 字节，已校验不含 `usb_tool`）。
- `last_orig_control.bin`：改动前 `0x0..0x20000` 完整 128KB 控制区（含 NVS WiFi 配置、`otadata`、`phy_init`）。
- `orig_factory_app.bin`：原厂 `factory` 应用镜像（5,544,321 字节）。
- `orig_ota0_4mb.bin`：原厂 `ota_0` 小智分区完整 4MB 镜像（4,194,304 字节）。

恢复脚本：
- `desktop-power/scripts/restore-original.cmd`（Python：`restore_usb_mode.py`）：恢复原 `0x0..0x9000` bootloader+分区表，擦除 `otadata` 和 `usb_tool` 分区，不碰 NVS、`factory`、`ota_0`。
- 安装脚本：`desktop-power/scripts/install_usb_mode.py`（安装当前构建产物，需先有可用 COM 串口）。
- 原 USB 模式说明存档见 `desktop-power/docs/usb-mode-legacy-README.md`。
