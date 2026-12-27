# AGENTS.md — ESP32-S3-Touch-LCD-1.54 工作区指南

适用工作区：`C:\Users\yechen\Desktop\esp32-box`。在与本板交互或修改 `desktop-power` 固件前，先读本文件与根目录 `README.md`。

## 0. 核心工作原则（遵循用户全局要求）
- **编码前思考**：不假设、不掩盖困惑；歧义先说明假设或询问；区分“原厂本来如此”与“本次改动引入”。
- **简洁优先**：最少代码解决问题，不做未要求的抽象/配置项/过度兼容；UI 主循环严禁引入阻塞调用。
- **精准修改**：只改点名范围，不顺手重构或清理无关代码；每一行改动可追溯到请求。
- **目标驱动执行**：先定义可验证标准并循环验证到通过；未在真机/真实系统上验证的结论必须明确标「未验证/未实测」，不得把“理论上可行”写成已验证。

## 1. 项目现状（一句话）
当前 `factory`（`0x20000`）已刷入 `desktop-power`（整合版源码桌面：6 个图标含 USB MSC U盘入口 + 省电态），原 `usb-mode` 文件夹已并入 `desktop-power` 后删除。`usb_tool` 分区（`0xEC0000`）与带 USB 检测钩子的 bootloader（`0x0`）保留原样；`ota_0`（`0x670000`）仍保持原字节不动。

## 2. 硬件与刷机红线（最高优先级）
1. **禁止** `erase-flash` 全片擦除；**禁止**写入/擦除以下区域：
   - `ota_0`：`0x670000` 大小 `0x400000`（小智 AI）
   - `assets`：`0xA70000` 大小 `0x450000`（界面图标/资源）
   - `nvs`：`0x9000` 大小 `0x4000`（WiFi 密码与用户配置）
2. 只允许写入的区域：
   - `0x20000`：`factory`（最大 `0x650000`）。**写入仅限用户已授权的固件（如 `desktop-power` 或原厂省电补丁）**；写入前必须确认 `backup/orig_factory_app.bin` 完好（5,544,321 字节，SHA256 `f252748ec8c72da81e2ede4ad522a71e4ea16239c12316f1bdf62ae4e3b93ce6`），且必须保留一键刷回该备份的恢复路径（`python factory-power/flash_factory.py --restore`）。
   - `0x0`：bootloader（必须 `< 0x8000`，即 `< 32768` 字节）
   - `0x8000`：分区表（保持 6 个原分区的偏移/大小完全不变，只保留 `usb_tool` 在 `0xEC0000` / `0x140000`）
   - `0xEC0000`：`usb_mode_tool.bin`（必须 `< 0x140000`）
   - `0xD000`：`otadata`（仅测试/切分区时写）
   - 分区表参考文件一律用 `partitions.csv`；**不要**使用微雪 git 里 `06_esp-brookesia/partitions.csv` 的旧偏移。
3. 修改引导或分区前，先确认 `backup/` 中纯净备份完好（`original_boot_ptable.bin` 为 `0x9000` 字节且首字节 `0xE9`）。
4. TF 卡操作红线：**绝不格式化 TF 卡**（代码里 `format_if_mount_failed=false`、`do_not_format=true` 不得改成 true）；U 盘模式下 ESP 侧不挂载 FATFS，切给电脑前/从电脑收回时必须正确卸载或断开，防止 FatFS 与 Windows 同时写盘。
5. 设备有电池 + `GPIO2`（`BAT_EN`）电源自锁：拔 USB 线不一定断电。若需冷上电，拔 USB 后长按 PWR 走原厂软件关机，或断开电池插头约 10 秒再恢复供电。

## 3. 本机 ESP-IDF 构建环境（已验证可用）
- 本机为 EIM 安装的 **ESP-IDF v5.5.6**（`export.bat` 不适用于 EIM，须 dot-source PowerShell profile）：
  ```powershell
  $env:GIT_CONFIG_COUNT='1'; $env:GIT_CONFIG_KEY_0='core.autocrlf'; $env:GIT_CONFIG_VALUE_0='false'
  . 'C:\Espressif\tools\Microsoft.v5.5.6.PowerShell_profile.ps1'   # 若不存在，取 C:\Espressif\tools\Microsoft.*.PowerShell_profile.ps1 最新一个
  cd C:\Users\yechen\Desktop\esp32-box
  pwsh -NoProfile -File build.ps1
  ```
- `desktop-power` 需要 Component Manager 解析受管依赖（本地 `tinyusb` 0.21.0 和 `esp_tinyusb` 2.4.0 已放在 `components/` 下，不会重复下载 tinyusb）；禁止 `-DIDF_COMPONENT_MANAGER=0` 构建它。
- 编译产物路径：`build/desktop_power.bin`（对应 `0x20000`）。
- 每次改完构建必须检查：`desktop_power.bin <= 0x650000`。`build.ps1` 已内置尺寸、分区表、关键符号与禁擦除检查。

## 4. esptool / 原生 USB-JTAG 串口踩坑（重要，都是实测结论）
1. **本机 Python `esptool` v5.7.0** 的参数 `--before`/`--after` 在部分调用解析下要求下划线格式：使用 `--before default_reset --after watchdog_reset`（或 `--before default-reset --after watchdog-reset`，若报 invalid choice 立即换全下划线）。
2. **刷完固件后严禁使用默认 `--after hard_reset` 收尾**：在原生 USB-JTAG（`303A:1001`）下，`hard_reset` 会保持 IO0 低电平使芯片重新进入 `DOWNLOAD(USB/UART0) waiting for download`（现象：屏幕全黑、无应用日志、像“变砖”）。**应使用 `--after watchdog_reset`**，看门狗复位能干净执行 Flash 应用。
   - 若发现芯片停在 ROM 下载模式：用 `esptool --chip esp32s3 -p <PORT> --before no_reset --no-stub read_mac` 检测（若立即应答 MAC，则确认在 ROM loader，执行一次 `watchdog_reset` 即可拉起 Flash，不用慌，固件没坏）。
3. **抓串口日志的时机**：看门狗复位瞬间 COM9 会断开重枚举，旧 `pyserial` 句柄要么报错 `PermissionError(13)`，要么变成只返回空字节的“死句柄”。读日志要**打开新句柄并重试循环**，或设 `timeout=0.05` 并在异常时关句柄重开；不要对 `esptool` 返回的 port 句柄直接 `read(8192)`（esptool 的默认超时可能阻塞等满 8192 字节）。
4. **COM9 在原厂桌面消失是正常现象**：选择器里 `esp_restart()` 回 `factory` 后，原厂 `01_factory` 把控制台切到 GPIO43/44 UART0，USB-JTAG 串口不再枚举。要再次通过 COM 口刷机：用冷上电让它进入 `usb_tool` 选择器（选择器配置 `CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`，COM 口会出现），再用 esptool 刷 `0xEC0000`（不要用 reset 回 factory 的方法中断它）。
5. **不要随意动 `serial.Serial` 的 `dtr`/`rts` 状态位**：`RTS=True` 在 USB-JTAG 上对应拉低 EN（复位），`DTR=True` 对应拉低 IO0（下载引导），组合不对就会把板子送进下载模式。打开监听句柄前在 `.open()` 之前预置 `dtr=False, rts=False`。
6. **先按 VID/PID 找端口**：脚本不要写死 `COM9`，用 `serial.tools.list_ports` 过滤 `vid==0x303A and pid==0x1001`；写 `0xec0000` 前确认确实是 `usb_tool` 分区，严禁按 IDF 默认 `0x20000` 把 `usb_mode_tool.bin` 写到 `factory` 上！

## 5. bootloader 钩子（`bootloader_components/usb_boot/usb_boot.c`）不变量
- 官方机制：项目根 `bootloader_components/` 下的组件会被 bootloader 子工程自动编译，靠 `-u bootloader_hooks_include` 拉入静态库；定义强符号 `void bootloader_after_init(void)` 覆盖弱钩子（已在 `nm` 验证为 `T` 强符号）。
- 该钩子运行在 `bootloader_init()` 之后、`select_partition_number()` 之前，此时 `bootloader_mmap` / `bootloader_flash_write` / `bootloader_flash_erase_sector` 均可用。
- **禁止**用 `esp_rom_get_reset_reason(0) == 0x01` 区分“冷上电插 USB”和“看门狗复位”：ESP32-S3 芯片级原因码里冷上电/掉电/超级看门狗都复用 `0x01`。
- 当前正确的状态机（改动时不得破坏）：
  1. 先检查并清除 RTC 一次性标志 `FORCE_FACTORY`（地址 `0x50001800` 起 3 个 `uint32_t`：`magic=0x55424631`、`cmd=0xFA`、`chk = magic ^ cmd ^ 0xA5A5A5A5`），命中则直接放行 `factory`（不弹窗，防循环）。
  2. 若 `+` 键（GPIO4）按住低电平 → 强制写 `usb_tool` 的 `otadata`。
  3. 否则若 `otadata` 当前显式选择了其他 OTA 槽位（如 `AIChats` 指向 `ota_0`）→ 不干预，让 bootloader 正常启动它。
  4. 否则检测 USB-JTAG `INT_RAW` 中的 SOF / BUS_RESET / IN_TOKEN 事件（约 450ms 窗口，连续 3 次命中即返回），检测到电脑数据主机才写 `usb_tool` 的 `otadata`。
- **写 `otadata` 选 `usb_tool` 必须按槽位算序列号**：OTA 分区数 `app_count` 与 `usb_tool` 槽位序号从分区表（type=0、subtype `0x10~0x1F`）动态统计；目标 `ota_seq` 满足 `(ota_seq - 1) % app_count == tool_slot`。不要硬编码 `ota_seq == 2`（`app_count` 变化后模运算槽位会变）。

## 6. 选择器 / U 盘 UI（`main/main.c` 与 `main/font_zh.h`）坑点
- UI 主循环由 `poll_input()`（25ms 周期）驱动，**绝对不要在主循环里加阻塞的 `getchar()` 或未验证非阻塞属性的 `poll()`/`read()`**——之前测试钩子加 `poll` 后 `getchar()` 阻塞导致触屏全部失灵。
- `main.c` 任何中文文案改动后，必须跑脚本检查用到的每个非 ASCII 字符都存在于 `font_zh.h` 字模表里（漏字会直接不显示）。
- `font_zh.h` 布局固定 **24 行 × 每行 3 字节（72 字节）**；`draw_text()` 按 `row * 3` 寻址，修改字模生成脚本时必须保持该 stride 不变。
- ASCII 字模宽度固定 `w = 22`（之前写死 `w=12` 把 `U`、`W` 右边裁掉了）；CJK 宽度 `w = 24`。改字模后建议打印目标字母的点阵并检查最右列无裁切。
- 改完 U 盘界面函数后，确认 `start_usb_msc_mode()` 返回 `ESP_OK` 之后、进入 `while(true)` 之前确实调用了 `draw_msc_screen()`（曾漏掉该调用导致屏幕停留在启动提示但 USB 已工作）。
- 当前用户已确认的界面偏好：选择页按钮下方**不显示小字**、主标题垂直居中；U 盘页只显示顶部标题「传输文件」和底部「退出返回桌面」按钮。未经用户要求不要加回说明小字。

## 7. 按键功能速查（回答用户前先看在哪个系统）
- 原厂桌面 / Music：`+`（GPIO4）与 `BOOT`（GPIO0）**不调音量**（Music 用屏幕滑条或 Settings→Sound）；PWR 单击关背光+停 WiFi（已刷入，功能待实测），长按关机。
- USB 选择器：`PWR` 切高亮，`+`/`BOOT` 确认高亮；U 盘模式下 `PWR` 短按退出回桌面。
- 小智 AI：`+` 单击音量 +10（长按 100），BOOT 单击音量 -10（长按静音，双击回桌面）。

## 8. 当前待跟进事项（截至文档生成时）
- 原厂省电补丁已刷入并通过读回校验；PWR 单击、触屏/按键唤醒、WiFi 断开重连和 120 秒自动省电仍待真机验收，未验收前不得宣称功能已修复。补丁工程在 `factory-power/`。
- 用户反馈“自带的 key 键和 boot 键调节音量失效”：已用 `verify-flash` 证明 `factory` 和 `ota_0` 与原始备份 100% 一致（非固件损坏），并已加固 `otadata` 槽位计算；已向用户解释各系统按键区别并请其在**小智 AI 界面**短按测试、观察屏幕 `VOLUME X` 通知。**该问题仍待用户反馈结果，后续先跟进此项，不要宣称已修复或已验证。**
- `AIChats` → 小智 → 双击 BOOT 回桌面的往返尚未整机实测（仅代码逻辑保护），若用户测试可顺便确认。

## 9. 常用文件与目录索引
- 根说明文档：`README.md`（设备硬件 GPIO 表、分区表、功能逻辑、验证清单）
- 原厂省电补丁工程：`factory-power/`（模块源码、镜像补丁器、10 项回归、刷写/恢复脚本）
- 自定义固件工程：``（整合版桌面+省电+USB MSC：`main/`、`components/`；当前 `0x0` 引导钩子源码归档在 `usb_boot_hook/usb_boot.c`）
- 脚本：`scripts/`（原 USB 选择器安装/恢复脚本，已改为引用 `backup/` 下的归档镜像）
- 备份：`backup/`（`original_boot_ptable.bin`、`last_orig_control.bin` 128KB 控制区、`orig_factory_app.bin`、`orig_ota0_4mb.bin`，以及归档的 `usb_hook_bootloader.bin`、`usb_mode_tool.bin`、`partition_table.bin`）
- 原理图：`docs/ESP32-S3-Touch-LCD-1.54-Schematic.pdf`
- 微雪官方参考工程缓存（若临时目录被清理可重新浅克隆 `https://github.com/waveshareteam/ESP32-S3-Touch-LCD-1.54`）：BSP 源码在其 `06_esp-brookesia/components/esp32_s3_touch_lcd_1_54/` 下；官方 TF 卡示例在 `Firmware/sdcard/`。
