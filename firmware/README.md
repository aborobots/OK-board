# OK board · ESP32-S3 设备端源码

版本 **23.1.9**，赛博鱼缸版。适配本项目 2026-11-30 硬件：ESP32-S3、16 MB Flash、8 MB 八线 PSRAM、560 × 170 屏幕。

包含语音键盘、Agent 工作台、电脑应用、自定义按键与摇杆、待机时钟、赛博鱼缸、LED 拼豆、小游戏、设置及 OTA。构建清单使用 `wb_nochat.c`，不启用小智对话或唤醒模型；保留的旧实现文件不参与编译。

## 编译

安装 **ESP-IDF 5.5.2** 及其 ESP32-S3 工具链，在 ESP-IDF 终端进入本目录：

```sh
idf.py build
```

使用随包提供的 `sdkconfig`、`partitions.csv` 和 `dependencies.lock`，不要删除配置后按其他开发板重新生成。第三方组件已放在 `managed_components/`，ESP-IDF 本身和编译器需要另行安装。

编译输出：`build/ok_board.bin`。这是应用镜像，不是 0x0 全量包。正常升级优先使用兼容的 OTA 流程；串口只写应用时须确认实际活动分区，不能一律按 0x10000 写入，也不要将应用镜像写到 0x0。首次完整烧录可使用 ESP-IDF 生成的烧录清单。

## 目录

| 路径 | 内容 |
| --- | --- |
| `main/` | 设备程序、屏幕绘制、驱动接口与编译资源 |
| `assets/` | 鱼缸美术、Logo、时钟、灯效及 OTA 验签公钥 |
| `managed_components/` | 当前工程使用的第三方组件，部分音频组件附带厂商预编译库 |
| `licenses/` | 第三方许可与署名 |
| `tools/` | 鱼缸资源和开机 Logo 转换脚本；正常编译无需运行 |
| `config/` | 可选天气服务配置示例 |
| `SOURCE_SHA256.json` | 原工程文件的 SHA-256 校验清单 |

## 天气服务

源码包不含作者的天气服务凭据。没有配置时可以编译，天气服务显示不可用。

如需天气，创建 `private/`，将 `config/weather_credentials.example.h` 复制为 `private/weather_credentials.h`，填入自己的和风天气 API Host 与 API Key 后重新编译。Host 不含 `https://` 或路径。不要公开 `private/`；嵌入固件的 API Key 可被提取，应设置配额和使用限制。

## OTA

`assets/ota-public.pem` 是验签公钥，不是私钥。独立运营 OTA 服务时需配置自己的服务和签名密钥，并替换设备内的验签公钥；不能用原项目的公钥签署自己的更新。

## 硬件注意

GPIO38 用于 NS4168 CTRL；BOOT 阶段关闭功放依赖外部 10 kΩ 下拉，应用程序不能替代硬件下拉。GPIO39 用于读取充电指示信号，软件纯输入不构成过压保护；接入前须确认信号电平符合 ESP32-S3 的输入要求。本源码不适用于任意同型号开发板。

本包仅含设备端源码和构建依赖，不含上位机、服务端、已烧录的用户数据、私有配置或编译缓存。原工程源码保持不变。
