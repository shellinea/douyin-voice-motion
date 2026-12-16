# Douyin Voice Motion · 开合调节 V3

ESP32-S3 语音机器人：抖音直播调度、现场语音对话与舵机动作。此仓库为去标识化应用源码，不是可直接烧录的整机工程。

- firmware/：设备应用层；需要自行提供 ESP-IDF 5.3.2、ADF、板级 SDK、定制 HTTP 组件、资源、授权和本地配置。
- src/live-gateway/：电脑网关；src/live-extension/：浏览器端。配对、地址及触发词请按设备配置，示例触发词为“小播”。

## 版本

| 标签 | 变化 |
| --- | --- |
| `douyin-baseline` | 直播调度基线，说话时随机开合。 |
| `mouth-v1` | 根据播放侧 PCM 检测发声和停顿。 |
| `mouth-v2` | 闭嘴、微张、张嘴三态节奏，独立调试台。 |
| `mouth-v3` | 沿用 V2 时序和 RMS 阈值，只调整说话时的开合幅度。 |

V3 的 1 号舵机按口型选择脉宽：闭嘴 500/550/600 μs，微张 700/800 μs，张嘴 900/1000/1100/1200/1300 μs。音量不直接映射到行程。详见 [mouth_rhythm_pulse](firmware/components/qmsd_motor/qmsd_motor_expression.c)。

网关及扩展取自同一份工作区快照，并非其历史版本。

原始设备配置、凭据、音频、第三方 SDK、固件及本地历史未发布。示例地址及 OTA 地址不用于实际部署。
