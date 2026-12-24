# D1306 2.0.3 插话定位测试包

仅适用于 D1306。不要用 ESP32 的 esptool 直接写入。S3 的 ota203 构建已适配已知 2.0.0 和 2.0.2 到本包的升级，设备上原 vad2 不会拉取本包。部署时自行配置镜像地址。需支持 HTTPS Range、206 和准确 Content-Length。上线和设备实测待核对。

以 2.0.2 快照为基础，仅替换 source/app_doa/doa_app_handle.c。播放中发生 VAD 后等停播并连续空闲 80 ms，合计限时 800 ms。用户仍在说话才从新帧开始收集，达到 20 帧且算法空闲后提交。采集中 VAD 结束或再次播放即取消，已提交时允许计算在句尾完成。插话总时限 1900 ms。未更改唤醒词和正常开口的起始逻辑。

本机构建使用 build-d203 下独立的 qiyin_V1.0.5_250624 SDK 文件副本，保留原 project_file/build/source_file.mk。使用 Nuclei GCC 9.2.0 在 projects/offline_asr_alg_pro_sample/project_file 执行 make -j6 build/offline_asr_alg_pro_sample.elf，用 riscv-nuclei-elf-objcopy -O binary 提取 build-d203/cpu.bin，复制为 build-d203/user_code/[0]code.bin。保留原 2.0.2 的 [1]code.bin，使用 ci-tool-kit merge user-file -i build-d203/user_code 合并。在工程根执行 python D1306_VER/doa-v2.0.3/package_firmware.py 复核固定输入并打包。运行 python tests/frontend_doa.py 对照原版和新版模拟结果。

本版沿用项目自有整包脚本方式。验证内容见 manifest.json 和打包脚本，不能替代设备启动、音频、声源方向及打断实测。

公开版仅提供相对 2.0.2 的应用补丁。请在本地 2.0.2 的 source 目录应用 interruption-doa.patch，并将更新后的 app_doa/doa_app_handle.c 放入 2.0.3 对应目录。回放测试需自行准备两个版本的源码和镜像、原版 D1306_base.bin 及相应开发工具。
