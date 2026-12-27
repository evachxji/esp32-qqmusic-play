# 原厂应用与替代版本

范围：根目录文档记载的 9 个原厂图标，按本次锁定的公开仓库对照。“未找到”仅指这些来源，不代表不存在其他公开版本。**新桌面编入 5 项，缺 4 项。所有应用交互均未真机实测。**

| 应用 | 原版二进制路径或线索 | 状态 | 原因 / 实际采用 |
|---|---|---|---|
| AIChats | `AIChats/AIChats.cpp` | 变体未采用 | C5、C6 的 `AIChats.hpp:6` 均是 `using AIChats = XiaozhiApp;`，不是原厂切换至 `ota_0` 的实现。没有伪装入口，也没有切分区逻辑。 |
| EBook | `EBook/EBook.cpp` | 未找到 | 三个来源中未定位对应桌面应用，未放占位图标。 |
| mic analyzer / SpecAnalyzer | `SpecAnalyzer/SpecAnalyzer.cpp` | 未找到 | donor 的 MicTest 不是频谱分析器。 |
| VideoPlayer | `VideoPlayer/VideoPlayer.cpp` | 未找到 | 未定位对应 Brookesia 播放器，未用独立视频示例冒充。 |
| Music / App_Music | `App_Music/music_play.cpp` | 采用 C5 变体，非原版同源 | 原版未找到；移植 `Music/Music.cpp` + `service/music_file.c`，只接入 MP3 播放。 |
| Settings | `Settings/Settings.cpp`、`Settings/wifi_service_drv/wifi_service_*.c` | 同名应用已适配 | C5 UI + S3 IDF STA，非原厂 WiFi 实现；仅已保存网络重连和扫描，不提供配网。 |
| Photos | `Photos/Photos.cpp` | 同名应用已适配 | C5 照片浏览器，改用 S3 BSP 挂载点。 |
| GravityBall | `Qmi8658Ball/Qmi8658Ball.cpp` | 同名应用已适配 | C5 校准和运动逻辑，改用 S3 共享 I²C 和 BOOT。 |
| Squareline | 原版精确路径未核实 | 保留 S3 公开示例 | `brookesia_app_squareline_demo/esp_brookesia_app_squareline_demo.cpp`。 |

同名不代表逐字同源；具体提交和差异见 [源码映射](source-mapping.md)。
