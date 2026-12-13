# 无线U盘 · ESP-IDF 源码

版本 **v1.9.0**，目标 **ESP32-S3**，使用 **ESP-IDF 5.5.5**。本目录是从当前工程整理的独立源码副本，包含本地依赖与补丁，可单独复制后构建，不依赖上级工程目录。未包含编译缓存、历史固件、设备备份及详情页素材。

## 目录结构

| 路径 | 内容 |
| --- | --- |
| `main/` | 应用、存储、网络、SMB、显示、按键与设置源码 |
| `web/index.html` | 内嵌网页管理界面，编译时由 `main/CMakeLists.txt` 打包 |
| `components/` | 本地 TinyUSB、esp_tinyusb、LVGL、FatFs 与 SMB 适配层 |
| `vendor/libsmb2/` | libsmb2 完整源码、项目修改及许可证 |
| `assets/fonts/` | 字体源文件与许可证，生成的固件字库位于 `main/ui_font.c` |
| `scripts/` | 环境、依赖校验、编译、烧录、打包及字库生成脚本 |
| `tests/` | 主机逻辑、硬件引脚、网页与固件产物检查 |
| `hardware/` | 归档 BOM、网表与 2026-10-29 / 12-12 / 12-13 引脚修订记录 |
| `docs/` | 屏幕按键说明、Web API、硬件审计及 USB 补丁 |
| `sdkconfig` / `sdkconfig.defaults` | 当前构建配置与默认配置 |
| `partitions.csv` | NVS、双 OTA 应用槽及诊断分区 |
| `dependencies.lock.json` | ESP-IDF 版本、工具版本及本地依赖摘要 |
| `SOURCE_SHA256SUMS.txt` | 本次整理的源码文件 SHA-256 清单 |

## 编译

当前配置为 ESP32-S3、16 MiB Flash、8 MiB Octal PSRAM、DIO 80 MHz。BOM 模组标注 N8R8，与当前固件的 16 MiB Flash 配置不同，使用前应按实际模组核对容量。

已启用 ESP-IDF 5.5.5 环境时，在本目录执行：

```powershell
python scripts/lock_dependencies.py
idf.py build
```

Windows 也可使用项目脚本：

```powershell
./build.ps1
```

脚本默认 SDK 位于 `C:\esp\v5.5.5\esp-idf`、工具位于 `C:\Espressif`。其他安装位置可先设置 `READER_IDF_ROOT` 和 `READER_TOOLS_ROOT`；具体工具版本与 Python 环境路径见 `scripts/env.ps1`。依赖已随源码提供，工程关闭自动组件下载，无需另外复制上级目录文件。

构建结果位于 `build/`。`build/wireless_tf_reader.bin` 是用于网页 OTA 的应用镜像；不能把合并整片镜像用于 OTA。`build/smartdisk-single.bin`（或 `release/wireless_tf_reader-first-flash.bin`）是供首次烧录的单文件镜像：它从 0x0 连续写入，0x9000–0xF000 的 NVS 间隙会以 0xFF 填充，因此会清除已保存的 Wi-Fi、SMB 与设备密码。需要保留设置时只烧写 `wireless_tf_reader.bin` 到 0x20000，或使用 OTA。

## 烧录

当前源码对应 **2026-12-13 改用 I2C OLED 后的硬件**：

| 信号 | GPIO |
| --- | --- |
| SD CLK / CMD | 43 / 38 |
| SD D0 / D1 / D2 / D3 | 12 / 13 / 14 / 47 |
| OLED SCL | 11 |
| OLED SDA | 21 |
| MODE_KEY / 左键 | 18 |
| 中键 / BOOT | 0 |
| 右键 | 5 |

完整管脚定义见 `main/board.h`。2026-10-29 把 LCD_RST 与 R13 上拉整网移到 GPIO3，MODE_KEY、SW3、R16、C12 整网移到 GPIO18；2026-12-12 按新的 TF 表把 SD 移到 IO43/38/12/13/14/47，并把冲突的 LCD MOSI 从 IO47 移到 IO21、背光网络 R14/Q1/R15 从 IO38 移到 IO11。2026-12-13 拆掉 TFT，把 IO11 改作 OLED SCL、IO21 改作 SDA，并拆除背光网络 R14/Q1/R15；模块自带 I2C 上拉。原 LCD_CS(9)、LCD_DC(45)、LCD_RST(3)、LCD_SCLK(48) 不再使用。GPIO46 保持悬空并使用芯片内部下拉或可靠低电平；GPIO3 保留 10k 上拉，仍为 JTAG 来源绑带。

IO43 同时是 UART0 TXD，因此 `sdkconfig` 关闭了 UART0 控制台（`CONFIG_ESP_CONSOLE_NONE`）和 bootloader 日志；烧录仍走 UART0（IO43/44），运行期日志从网页 `/api/logs` 读取。复位瞬间 ROM 仍会在 IO43 输出一小段启动信息，此时卡尚未初始化。

按住 BOOT 接通电源，ROM 下载端口枚举后松开，在本目录执行（端口改为实际值）：

```powershell
./flash.ps1 -Port COMxxx
```

默认烧录本目录刚构建的分离镜像，并保留 NVS。需要生成发布镜像时运行 `./build.ps1 -Package`；`-FirstFlash` 仅用于明确需要覆盖整片镜像及配置间隙的首次烧录。本次源码整理不执行设备烧录。

## 源码入口

| 模块 | 文件 |
| --- | --- |
| 应用初始化与模式交接 | `main/app_main.c` |
| GPIO 与板级定义 | `main/board.h` |
| TF、文件系统与存储所有权 | `main/storage.c` |
| Wi-Fi 与联网 | `main/network.c` |
| HTTP 接口与网页 | `main/web.c`、`web/index.html` |
| SMB 共享与目录配置 | `main/smb_server.c` |
| OLED 显示（SH1106，I2C） | `main/display.c` |
| LVGL 页面与交互 | `main/dashboard.c`、`main/buttons.c` |
| NVS 配置 | `main/settings.c` |
| 日志、诊断与吞吐量 | `main/diagnostics.c`、`main/traffic.c` |

默认热点、网页登录与 SMB 密码为 `12345678`；网页设置支持修改。SMB 用户名为 `esp32`，默认共享 `TFTEST`、目录 `/smb-test`，网页支持修改名称并选择共享目录。SMB 支持所选目录及其子目录的浏览、创建、重命名和空目录删除；1 MiB 人为写入上限已移除，单文件仍受 32 位 VFS 限制，约 2 GiB。USB 与无线独占访问同一张 TF 卡，切换前需安全弹出或关闭文件并卸载。

## 检查与许可证

```powershell
python scripts/lock_dependencies.py
python tests/check_hardware.py
./scripts/test.ps1
```

完整主机测试另需 MSVC、Node.js 等环境；仅编译固件不要求这些工具。构建、依赖摘要及静态检查不代表实板启动、OLED 显示或 SMB 性能验证。

第三方许可证与修改说明见 `THIRD_PARTY_NOTICES.md` 及各依赖目录；整理时保留了完整本地依赖，未重新定义应用源码许可证。
