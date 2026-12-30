# esp32-qqmusic-play

基于微雪 **ESP32-S3-Touch-LCD-1.54** 开发板、整合在 `desktop-power` 桌面固件（ESP-IDF v5.5 + LVGL 9 + ESP-Brookesia）里的独立音乐投放应用 **QQ Fav**。

开发板本身不通过蓝牙解码音频，而是通过局域网 **QPlay 2 队列协议**把 QQ 音乐「我喜欢/我的收藏」推送给华为 **SOUND X** 音箱，由音箱自行联网拉流播放。

## 功能特性

- **QQ Fav 桌面应用**：定制桌面图标，位于桌面第一页第 2 个位置；桌面按 `BOOT` 键一键进入（桌面息屏时按 `BOOT` 先亮屏并进入）。
- **三歌源切换（收藏 / 刷歌 / 30首）**：右下角歌源按钮循环切换三种歌源并立即推送给音箱播放；收藏与刷歌边播边补（`InsertTracks`，刷歌按 `GetRadarSong` 分页并按 `mid` 去重），每日30首一次性推满 30 首（`dirid=202`，PSRAM 缓冲逐首解析防大 JSON 截断）。
- **右上角退出**：退出按钮位于右上角（宽 102 与现有按钮一致），整个右上角四分之一屏幕（120×120 象限）点击均可退出并停止音箱播放。
- **随机 / 循环与播放来源记忆**：播放顺序（随机/循环）与右下角来源（收藏/刷歌/30首）均持久化到本机 NVS，退出重进、断电重启后都保持；随机模式下首曲从歌单随机抽取，切歌与自动连播由开发板本地随机调度（音箱 UPnP 原生不支持 `RANDOM`）。
- **音量与播放控制**：`+` 键音量加、`BOOT` 键音量减、`PWR` 短按播放/暂停；顶部单一状态槽互斥显示音量进度条 / 模式提示 / 播放暂停提示（2 秒自动隐藏，不叠加）；左上角默认显示电池百分比（参考桌面 ADC 电量），音量/播放暂停/切歌切源时自动隐藏，2 秒后恢复。
- **退出即停音箱播放**：点击「退出」同时停止开发板任务并向音箱发送 `Pause` + `Stop`。 若上次为异常退出/后台被杀/板子重启且音箱仍在播放上次本应用推送的队列，重进 QQ Fav 会直接接管当前进度与曲目，不打断音箱也不重推（其他设备推的歌不接管）。
- **10 秒自动省电与唤醒保护**：10 秒无操作黑屏关 WiFi（扫码期间不息屏）；唤醒后中间三行显示 loading 转圈动画，只做状态只读对齐，直到 WiFi 恢复且音箱响应后恢复；期间除退出外所有屏幕按钮与音量加减操作一律丢弃。
- **本机扫码登录获取 Cookie**：不再从云端或内置配置拉取 Cookie；本机 NVS 无 Cookie 或 Cookie 失效时，开发板屏幕直接显示 QQ 登录二维码，手机 QQ 扫码确认后由开发板换取并验证 Cookie，保存到本机 NVS（不上传云端）。
- **PC 扫码自动上传 Cookie 工具**：基于 `pywebview`（WebView2）扫码登录 QQ 音乐，自动抓取 HttpOnly Cookie、验证取链并上传到云端。

## 目录结构

- `main/music_cast_*`：QQ Fav 界面、QPlay 控制、QQ 音乐接口与本机 Cookie 优先级控制。
- `main/qq_qr_*`：板端 QQ 扫码登录（取码、长连接轮询、官方授权换票、Cookie 存 NVS）及纯解析逻辑。
- `main/qq_music_cookie.h`、`main/cookie_cloud_config.h`：**仅旧 PC Cookie 工具/云函数使用**（已被 `.gitignore` 忽略），固件已不再引用。
- `cloud/qq_cookie_store/`：腾讯云 CloudBase HTTP 云函数（Node.js，通过环境变量校验上传/读取 Token）。
- `scripts/deploy_cookie_cloud.py`：部署云函数并自动生成 `cookie_cloud_config.json` 与 `main/cookie_cloud_config.h`。
- `scripts/qq_cookie_assistant.py`：WebView2 扫码登录与自动上传工具源码。
- `scripts/upload_qq_cookie.py` / `scripts/上传最新Cookie到云端.cmd`：从文件上传最新 Cookie 到云端。
- `scripts/flash_qqmusic_app.py`：只刷 `0x20000`（`factory`）并做 `verify_flash` + `watchdog_reset` 的安全刷写脚本。
- `tests/`：主机端回归测试（电源策略、状态流、QPlay 辅助函数、源码安全断言）。

## 编译前准备

固件编译**无需任何 Cookie 或云端 Token 头文件**：开发板首次进入 QQ Fav 时直接在屏幕上弹二维码扫码登录，Cookie 保存在本机 NVS（命名空间 `qq_fav`）。旧的 `scripts/` 下 PC 扫码/云函数脚本仅作归档保留，不再参与固件逻辑。

## 构建、测试与刷写

- ESP-IDF v5.5.x（本工程需要 Component Manager；`components/` 下已包含本地依赖组件）。
- 构建与主机测试：
  ```powershell
  pwsh -NoProfile -File ./build.ps1
  python tests/test_desktop.py -v
  ```
- **刷机红线**：
  - 只写 `0x20000`（`factory`），**禁止** `erase-flash`。
  - **不要**使用 IDF 默认打印的 `flash` / `flash_args`（会覆盖引导、分区表、otadata）。
  - 严禁擦写 `ota_0`（`0x670000`）、`assets`（`0xA70000`）、`nvs`（`0x9000`）。TF 卡绝不格式化。
  - 安全刷写命令（自动按 `303A:1001` 查找端口并 `watchdog_reset`）：
    ```powershell
    python scripts/flash_qqmusic_app.py
    ```

## 打包 PC 扫码工具

在已安装 Python 3.12、`pyinstaller` 和 `pywebview` 的环境上打包，将 `scripts/cookie_cloud_config.json` 作为数据文件一起打包（`--collect-all webview --collect-all clr_loader`，窗口后端使用 `winforms` / `edgechromium`）。打包产物（`tools/*.exe`、`tools/pyinstaller_build/`）均已加入 `.gitignore`。
