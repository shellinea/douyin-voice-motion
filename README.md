# Douyin Voice Motion · 抖音直播调度基线

ESP32-S3 语音机器人：抖音直播调度、现场语音对话与舵机动作。此仓库为去标识化应用源码，不是可直接烧录的整机工程。

- firmware/：设备应用层；需要自行提供 ESP-IDF 5.3.2、ADF、板级 SDK、定制 HTTP 组件、资源、授权和本地配置。
- src/live-gateway/：电脑网关；src/live-extension/：浏览器端。配对、地址及触发词请按设备配置，示例触发词为“小播”。
- 版本标签：douyin-baseline 随机说话动作；mouth-v1 播放侧 PCM 检测；mouth-v2 三态口型和独立调试台。网关及扩展取自同一份工作区快照，并非其历史版本。

原始设备配置、凭据、音频、第三方 SDK、固件及本地历史未发布。示例地址及 OTA 地址不用于实际部署。
