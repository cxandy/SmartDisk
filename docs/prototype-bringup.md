# Smart Disk 原型上板验证

本文只描述**当前私有原型**（AI Wireless Disk 1.9.0 + MSC/NCM 本地修改）。所有项目均为待实测，不要因为编译通过就写成已验证。

## 1. 构建与烧录

环境：ESP-IDF **5.5.1**（上游声明 5.5.5；5.5.1 已编译通过）。本机路径示例：

```bat
set IDF_TOOLS_PATH=E:\ESP-IDF\v5.5.1
set IDF_PYTHON_ENV_PATH=E:\ESP-IDF\v5.5.1\python_env\idf5.5_py3.11_env
call E:\ESP-IDF\v5.5.1\esp-idf\export.bat
cd /d D:\coder\SmartDisk\firmware\smartdisk
idf.py build
idf.py -p COMx flash
```

- UART0：只用于烧录（IO43/44，115200）。2026-12-12 起 IO44 复用为 SD CLK，应用控制台和 bootloader 日志都已关闭（`CONFIG_ESP_CONSOLE_NONE`、`CONFIG_BOOTLOADER_LOG_LEVEL_NONE`），运行期日志改从网页 `/api/logs` 读取；复位瞬间 ROM 仍会输出一小段 banner。CDC 已关闭。
- 烧录前确认 `sdkconfig` 的 Flash 容量与模组一致。当前配置是 16 MiB；BOM 写的是 `N8R8`（8 MiB），量产前必须二选一，见 `hardware-audit.md`。
- 分区表结束于 8 MiB，两个 OTA 槽各 3.875 MiB；当前应用镜像约 1.44 MiB，单文件整片镜像约 1.56 MiB。
- 首次烧录时按住 BOOT 进入 ROM 下载；GPIO46 必须为低或不接。当前按键为左=42、右=39、中=40。

## 2. USB 复合设备

插入 USB 后，主机应看到 Espressif VID/PID `303A:4010`（原型 ID，发布前必须换）：

| 接口 | 类 | 端点 |
|---|---|---|
| 0 | MSC | `0x01` OUT / `0x81` IN |
| 1 | NCM 控制 | `0x82` IN |
| 2 | NCM 数据 | `0x03` OUT / `0x83` IN |

预期行为：

1. 主机枚举出一个 USB 大容量磁盘（TF 卡）和一个 USB 网卡。
2. USB 网卡通过 DHCP 取得 `192.168.7.2/24`，网关/设备地址 `192.168.7.1`。
3. 此时设备处于 **USB 模式**：卡由主机独占，Web/SMB 不启动；NCM 网卡有 IP，但 80 端口不应有服务。
4. 在 Windows 资源管理器中“安全弹出”该磁盘后，设备屏幕应提示可以切换；按 MODE（左键）或设备菜单请求 Wi-Fi，设备重新挂载 TF 卡并启动 Wi-Fi/HTTP/SMB。
5. 切回 USB：在 Web 界面点击“切换到 USB”（`POST /api/mode {"mode":"usb"}`）或设备菜单；固件会等待文件租约释放、卸载卡、重新把卡交给 USB 主机。主机可能需要重新挂载。

### 主机检查

Windows 11：

```powershell
Get-PnpDevice -PresentOnly | Where-Object { $_.InstanceId -like 'USB\VID_303A&PID_4010*' }
Get-NetAdapter | Where-Object InterfaceDescription -like '*NCM*'
ipconfig
```

Linux：

```bash
lsusb -d 303a:4010
dmesg | tail -40
ip link
ip addr show <ncm-iface>
sudo dhclient -v <ncm-iface>   # 或 NetworkManager 自动处理
curl -v http://192.168.7.1/    # 仅在 Wi-Fi 模式应成功
```

macOS：

```bash
system_profiler SPUSBDataType | grep -A 12 303a
ifconfig | grep -A 6 192.168.7
curl -v http://192.168.7.1/
```

> Windows 10 对 CDC-NCM 的原生支持不完整，可能需要厂商 INF；Windows 11 与 macOS/Linux 优先验证。若 NCM 网卡未出现，先看网页 `/api/logs` 中 `usb_net` 和 TinyUSB 的输出，再确认主机是否加载了 NCM 驱动。

## 3. A+ 切换检查

0. 上电后 OLED 应显示仪表页：标题、容量、已用和速度。若黑屏，在 CDC 执行 `display` 查看 `ready/error`；确认 SCL=IO11、SDA=IO21、地址 0x3C，且 IO11 上的背光网络 R14/Q1/R15 已拆除。按键检查：左右翻页，显示页可进入九行菜单（旋转/亮度/镜像/反色/测试图/恢复默认/返回），中键长按进入适配器模式。

1. 上电后不插卡：MSC 仍应枚举；设备应提示无卡。
2. 插卡后主机能看到 FAT32/exFAT 卷；可读写小文件。
3. 在主机写入一个 >4 GiB 的 exFAT 文件（或预置），确认资源管理器能显示。
4. 安全弹出后请求 Wi-Fi；确认 `/api/logs` 出现 `READER_WIFI`、HTTP 启动、SMB 启动。
5. Web 登录后下载该大文件，核对 SHA-256；用 `curl -r 0-1023` 验证 206 和 `Content-Range`。
6. SMB 连接后新建子目录、在子目录内新建/重命名文件、删除空目录；确认中文名称和长名称可显示。单文件超过 2 GiB 时应明确失败，而不是截断。
7. 在 Web 下载进行中请求切回 USB：应等待 lease 释放或明确拒绝，不能把正在读的卡直接拔给主机。
8. 重复切换 100 次，检查设置、Wi-Fi 配置、文件系统是否保留。

## 4. 已知未完成项

- SMB 支持共享目录下的子目录浏览、创建、重命名和删除空目录；单文件仍受 32 位 VFS 限制，约 2 GiB。
- Web 上传受 32 位 HTTP 请求长度限制，最大 4 GiB 减 1 字节；不支持续传。
- OTA 只做镜像校验，未做签名验证。
- TF 座没有 CD 引脚，固件不能自动检测插拔；依赖手动“重新扫描”。
- 无 VBUS 检测；USB 供电/挂起行为需实测。
- 尚未验证 NCM + MSC 同时工作、Windows/macOS/Linux 三平台枚举、Wi-Fi 吞吐、SD 峰值电流和 OTA 回滚。

## 5. 失败时优先收集

- 网页 `/api/logs` 的运行期日志（`app_main` 到模式切换）；UART0 控制台已关闭，只剩 ROM banner。
- 主机侧 USB 描述符：Linux `lsusb -v -d 303a:4010`，Windows USBView，macOS `system_profiler`。
- `storage_get_status()` 对应屏幕状态：模式、卡是否挂载、lease 数、USB configured/suspended。
- 若 MSC 能读但 NCM 不通：确认主机 NCM 驱动、DHCP 租约、`192.168.7.1` 是否可达；再看 `tinyusb_net_send_sync` 是否超时。
- 若切 Wi-Fi 后卡未挂载：确认主机已真正 eject（不是仅关闭窗口），并查看 `wifi_now()` 的挂载错误。
