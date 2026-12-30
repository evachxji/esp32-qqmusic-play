# esp32-qqmusic-play

基于微雪 **ESP32-S3-Touch-LCD-1.54** 开发板、整合在 `desktop-power` 桌面固件（ESP-IDF v5.5 + LVGL 9 + ESP-Brookesia）里的独立音乐投放应用 **QQ Fav**。

开发板本身不通过蓝牙解码音频，而是通过局域网 **QPlay 2 队列协议**把 QQ 音乐「我喜欢/我的收藏」推送给华为 **SOUND X** 音箱，由音箱自行联网拉流播放。

## 功能特性

- **QQ Fav 桌面应用**：定制桌面图标，位于桌面第一页第 2 个位置；桌面按 `BOOT` 键一键进入（桌面息屏时按 `BOOT` 先亮屏并进入）。
- **三歌源切换（收藏 / 刷歌 / 30首）**：右下角歌源按钮循环切换三种歌源并立即推送给音箱播放；收藏与刷歌边播边补（`InsertTracks`，刷歌按 `GetRadarSong` 分页并按 `mid` 去重），每日30首一次性推满 30 首（`dirid=202`，PSRAM 缓冲逐首解析防大 JSON 截断）。
- **右上角退出**：退出按钮位于右上角（宽 102 与现有按钮一致），整个右上角四分之一屏幕（120×120 象限）点击均可退出并停止音箱播放。
- **随机 / 循环模式记忆**：模式在应用退出重进后保持；随机模式下首曲即从全部收藏中随机抽取，切歌与自动连播由开发板本地随机调度（音箱 UPnP 原生不支持 `RANDOM`）。
- **音量与播放控制**：`+` 键音量加、`BOOT` 键音量减、`PWR` 短按播放/暂停；顶部单一状态槽互斥显示音量进度条 / 模式提示 / 播放暂停提示（2 秒自动隐藏，不叠加）。
- **退出即停音箱播放**：点击「退出」同时停止开发板任务并向音箱发送 `Pause` + `Stop`。
- **120 秒自动省电与唤醒保护**：保留桌面电源策略（黑屏关 WiFi，音箱照常播放）；WiFi 恢复后只做状态只读对齐，不打断音箱当前歌曲。
- **Cookie 云端同步**：开发板每次进入应用通过 HTTPS（`esp_crt_bundle_attach` 证书包校验）从腾讯云 CloudBase HTTP 云函数拉取最新 Cookie，失败时回退到内置兜底 Cookie。
- **PC 扫码自动上传 Cookie 工具**：基于 `pywebview`（WebView2）扫码登录 QQ 音乐，自动抓取 HttpOnly Cookie、验证取链并上传到云端。

## 目录结构

- `main/music_cast_*`：QQ Fav 界面、QPlay 控制、QQ 音乐接口、云端 Cookie 拉取。
- `main/qq_music_cookie.h`、`main/cookie_cloud_config.h`：**本地敏感配置（已被 `.gitignore` 忽略）**，参考同目录 `.example.h` 模板创建。
- `cloud/qq_cookie_store/`：腾讯云 CloudBase HTTP 云函数（Node.js，通过环境变量校验上传/读取 Token）。
- `scripts/deploy_cookie_cloud.py`：部署云函数并自动生成 `cookie_cloud_config.json` 与 `main/cookie_cloud_config.h`。
- `scripts/qq_cookie_assistant.py`：WebView2 扫码登录与自动上传工具源码。
- `scripts/upload_qq_cookie.py` / `scripts/上传最新Cookie到云端.cmd`：从文件上传最新 Cookie 到云端。
- `scripts/flash_qqmusic_app.py`：只刷 `0x20000`（`factory`）并做 `verify_flash` + `watchdog_reset` 的安全刷写脚本。
- `tests/`：主机端回归测试（电源策略、状态流、QPlay 辅助函数、源码安全断言）。

## 编译前准备（本地配置文件）

1. 复制模板并填入真实配置（**切勿提交真实 Cookie 或 Token**）：
   ```powershell
   Copy-Item main/qq_music_cookie.example.h main/qq_music_cookie.h
   ```
2. 配置云端 Cookie 接口（二选一）：
   - 已有部署好的 CloudBase 环境：复制 `main/cookie_cloud_config.example.h` 为 `main/cookie_cloud_config.h` 并填入 URL 和读取 Token。
   - 首次部署云端：参考腾讯云凭据配置 `tccli` 后运行 `python scripts/deploy_cookie_cloud.py`（会自动生成头文件和 `scripts/cookie_cloud_config.json`）。云函数通过环境变量配置 `COOKIE_UPLOAD_TOKEN` 与 `COOKIE_READ_TOKEN`。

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
