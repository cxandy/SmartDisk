# SmartDisk

ESP32-S3 无线 TF 读卡器固件（v1.10.0）。支持 USB MSC 读卡、Wi-Fi 网页管理、SMB 共享，以及 128×64 SH1106 I2C OLED 状态显示。热点模式支持强制门户（连上热点自动打开管理页），连接路由器后屏幕显示可扫描的网页二维码；网页支持 Wi-Fi 扫描和“试连成功才保存”。

## 固件下载

GitHub Actions 会自动构建单文件固件：

- Actions：https://github.com/cxandy/SmartDisk/actions/workflows/build.yml
- 下载最新成功运行的 Artifact `smartdisk-firmware`，其中 `smartdisk-single.bin` 为 0x0 起始的单文件合并镜像。

> `smartdisk-single.bin` 用于首次整片烧录，会覆盖 NVS（Wi-Fi/密码/配置会被清空）。仅升级应用请使用 `wireless_tf_reader.bin`（0x20000）或网页 OTA。

## 硬件（当前引脚）

| 功能 | GPIO |
| --- | --- |
| TF SDMMC | CLK=44, CMD=38, D0=12, D1=13, D2=14, D3=47 |
| OLED I2C (SH1106 0x3C) | SCL=11, SDA=21 |
| 按键 | 左=42, 中=40, 右=39 |
| USB | D-=19, D+=20 |

详细接线与改版记录见 `hardware/` 和 `docs/hardware-audit.md`。

用户说明书见 [`docs/user-manual-zh.md`](docs/user-manual-zh.md)。

## 本地构建

需要 ESP-IDF 5.5.x（本项目按 5.5.1/5.5.5 验证）。

```bash
idf.py set-target esp32s3
idf.py build
```

生成的应用固件：`build/wireless_tf_reader.bin`。合并单文件镜像：

```bash
python -m esptool --chip esp32s3 merge_bin -o build/smartdisk-single.bin \
  --flash_mode dio --flash_size 16MB --flash_freq 80m \
  0x0 build/bootloader/bootloader.bin \
  0x8000 build/partition_table/partition-table.bin \
  0xf000 build/ota_data_initial.bin \
  0x20000 build/wireless_tf_reader.bin
```

## 使用到的项目

| 项目 | 用途 | 许可证 |
| --- | --- | --- |
| [ESP-IDF](https://github.com/espressif/esp-idf) | ESP32-S3 SDK / 构建系统 | Apache-2.0 |
| [TinyUSB](https://github.com/hathach/tinyusb) | USB 设备栈 | MIT |
| [espressif/esp_tinyusb](https://components.espressif.com/components/espressif/esp_tinyusb) | TinyUSB 的 ESP-IDF 集成（含本地修改） | MIT |
| [LVGL](https://github.com/lvgl/lvgl) | OLED 界面绘制 | MIT |
| [QR Code generator](https://github.com/nayuki/QR-Code-generator) | STA 模式屏幕二维码 | MIT |
| [libsmb2](https://github.com/sahlberg/libsmb2) | SMB2/3 服务端支持（含本地移植） | LGPL-2.1 / GPL / BSD 等（见 `vendor/libsmb2/COPYING`） |
| [FatFs](http://elm-chan.org/fsw/ff/) | FAT/exFAT 文件系统（ESP-IDF 组件） | FatFs license |
| [Noto Sans CJK SC](https://github.com/notofonts/noto-cjk) | OLED 字体子集来源 | SIL OFL 1.1 |

第三方组件许可证与本地修改说明见 `SOURCE-NOTICE.md`、`vendor/libsmb2/`、`components/*/LICENSE*`、`assets/fonts/LICENSE.txt`。

## 版权

Copyright (c) 2026 cxandy. All rights reserved.

本仓库中的第三方代码与字体按其各自许可证分发。
