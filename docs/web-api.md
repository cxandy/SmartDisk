# 网页与接口

网页资源内置于应用，地址为设备屏幕显示的 IPv4 地址；设备热点地址为 `http://192.168.4.1`。不依赖 CDN。使用可信的本地 WPA2 网络，接口为本地 HTTP，未实现互联网远程访问或 TLS。

## 会话

`POST /api/login` 接收 JSON `{"password":"12345678"}`，成功返回 `csrf` 并设置 `sid` Cookie。最多四个会话；Cookie 为 `HttpOnly; SameSite=Strict`，有效期八小时。登录失败会限速。

除登录和网页本身外，接口都要求 Cookie。所有修改请求额外要求 `X-CSRF-Token`，其值来自登录或 `GET /api/session`。浏览器跨站请求被拒绝；不发送 CORS 许可头。不要把会话、CSRF 或设备密码放进 URL。

## 接口

| 方法、路径 | 参数或用途 |
|---|---|
| GET `/api/session` | 返回当前会话 CSRF |
| POST `/api/logout` | 清除当前会话 |
| GET `/api/status` | 存储、模式、网络、容量、OTA、运行时间、OLED 状态，以及 USB 读/写与 WiFi 文件接收/发送字节每秒速率、热点连接数、路由器 RSSI |
| GET `/api/config` | SSID 与显示参数，不返回保存的密码 |
| GET `/api/files?path=...&offset=0` | 最多 100 项；`next_offset=-1` 表示末页 |
| GET `/api/download?path=...` | 二进制附件；支持单段 `Range`、`ETag`/`If-Range`，4 GiB 以上文件可流式读取 |
| PUT `/api/upload?path=...` | 请求体为原始文件；`overwrite=1` 明确允许覆盖 |
| POST `/api/mkdir` | JSON `{"path":"/目录"}` |
| POST `/api/rename` | JSON `{"from":"/旧","to":"/新"}`，不覆盖目标 |
| POST `/api/delete` | JSON `{"path":"/文件或空目录"}`，不递归删除 |
| POST `/api/eject` | JSON `{}`，申请安全移除，等屏幕确认后拔卡 |
| POST `/api/rescan` | JSON `{}`，重新初始化并挂载卡 |
| POST `/api/mode` | JSON `{"mode":"usb"}`，结束无线访问 |
| POST `/api/wifi` | JSON `{"ssid":"名称","password":"密码"}`；空密码用于开放网络 |
| POST `/api/wifi/reset` | JSON `{}`，清除路由器信息，保留设备密码 |
| POST `/api/display` | JSON：`rotation`、`brightness`、`mirror_x`、`mirror_y`、`invert` 及测试图开关 |

速率字段为 `usb_read_bps`、`usb_write_bps`、`wifi_rx_bps`、`wifi_tx_bps`，约每0.5秒更新。它们统计成功处理的 MSC 块和网页文件/OTA 负载，不包含协议开销，也不是总 WiFi 射频流量。`ap_clients` 仅统计设备自身热点的客户端；连接上级路由器时由 `sta_connected` 和 `rssi_dbm` 表示状态。
| GET `/api/logs` | 最近 RAM 日志，纯文本 |
| POST `/api/ota` | 请求体为 OTA 应用 `.bin`，非 multipart、非合并镜像 |
| POST `/api/restart` | JSON `{}`，申请受控重启 |

路径从 `/` 开始；查询值用 UTF-8 百分号编码一次，JSON 中使用普通 Unicode 字符串。拒绝点目录、反斜杠、嵌入 NUL、无效 UTF-8、FAT 禁用字符及末尾点/空格。路径最多 511 个 UTF-8 字节，单个名称最多 255 个 UTF-16 单元。FAT32 单文件上限为 4 GiB 减 1 字节。

## 传输与恢复

文件访问和 OTA 使用一个异步工作任务，同一时刻只接受一项；状态、配置与日志仍由 HTTP 主任务响应。冲突返回 409。无卡、非 FAT32、USB 所有权或安全移除后的文件操作不会取得存储 lease。

上传以 8 KiB 缓冲写同目录 `.tfreader-*.part`，完整接收后执行 `fsync`、关闭并改名。覆盖时先把旧文件改为随机 `.bak`；新文件到位后删除备份。网络取消会清理临时文件并保留旧文件。FAT32 无日志，突然断电仍可能留下 `.part` 或 `.bak`：先检查并恢复需要的数据，再通过网页删除遗留项，不自动清理用户卡。

下载支持单段 `Range: bytes=start-end`、`bytes=start-`、`bytes=-suffix`：有效范围返回 `206 Partial Content` 和 `Content-Range`，越界返回 `416` 和 `Content-Range: bytes */总长`；多段范围或非法语法按完整 `200` 响应处理。响应带 `Accept-Ranges: bytes`、`ETag`（修改时间+长度）和 `Content-Length`，`If-Range` 只匹配该 ETag。为携带准确的 `Content-Length`，下载使用原始 HTTP 响应并声明 `Connection: close`，每个下载独占一条连接。上传不支持续传。目录分页按卡上的目录顺序，修改目录内容后应刷新第一页。修改文件名的大小写时可先改为一个临时名称，再改为目标名称。

下载和目录列表均通过 FatFs 64 位文件接口直接读取：下载可流式读取 4 GiB 以上文件，列表中的文件大小也保持 64 位。上传仍受 HTTP 请求长度（32 位 `size_t`）和 4 GiB 减 1 字节限制，暂不支持续传。

OTA 在存储所有权管理器关闭新访问后进行，先检查应用魔数、ESP32-S3 芯片号、项目名称和长度，再由 ESP-IDF 完整校验镜像。失败或断线会中止并恢复管理状态；成功选择新启动分区后保持 OTA 锁直到重启，不在重启前把卡交回 USB。

## 到板验证

1. 未登录访问状态、下载、上传、日志、OTA 均返回 401；正确 Cookie 缺 CSRF 的修改请求也应失败。
2. 以中文、空格、表情符号及较长名字上传并下载，核对 SHA-256；非法路径与编码 NUL 应被拒绝。
3. 上传中断开 Wi-Fi，原文件不丢失；确认之后再次连接可上传。填满卡得到空间错误，不自动格式化。
4. 大文件传输时另开页面读取状态；同时发起第二项文件请求得到 409。申请 USB 切换时等待存储 lease 释放。
5. 用 `curl -r 0-1023` 验证 206、`Content-Range` 和 1 KiB 数据；用超出文件长度的范围验证 416；对 4 GiB 以上文件取首尾范围并核对 SHA-256。
6. 错误芯片、其他项目、截断及损坏的 OTA 镜像均失败；有效镜像完成后重启并通过启动健康检查。
7. 输入错误路由器密码，约 30 秒后出现受保护热点；连接成功后断开路由器，验证回退与重连。

离板自动验证只覆盖真实 C 路径/镜像前置检查及网页脚本；SD、TCP 中断、射频、电源与 OTA 重启行为仍须按以上步骤实测。


## v1.6.0 新增

同现有修改接口，均要求已登录、同源校验和 `X-CSRF-Token`。

- `POST /api/brightness`：`{"brightness": 0..100}`，整数；保存到显示设置并立即写 SH1106 对比度寄存器，无需提交全部显示字段。
- `POST /api/smb`：`{"enabled": true|false}`，本次开机的共享开关，异步生效。关闭会中断 SMB 传输，停止后保留网页与无线连接。
- `GET /api/status` 新增 `smb_enabled`、`display_level`、`display_contrast`、`display_ready`、`display_on`、`display_error`。`display_contrast` 是 0–255 的寄存器值，不是物理亮度测量。显示任务约每 100 ms 刷新，轮询返回可能仍是上一周期。


## v1.7.0 密码管理与功能对齐

`POST /api/password` 需要有效会话及 CSRF，JSON 为 `{"current_password":"12345678","new_password":"Reader!88"}`。验证当前密码后保存新密码，要求 8–16 位 ASCII 33–126 的字符。成功响应后全部会话作废，清除 Cookie；延迟 750 ms 重配热点，SMB 自行停止旧会话并用新密码启动。配置不返回密码。NVS 保存失败时当前密码保持不变。

新设备默认密码 12345678；schema 1–4 的旧随机初始密码在首次升级到 schema 5 时迁移，其他配置保留。schema 5 中用户修改的密码跨重启和升级保留。

`POST /api/mode` 接收 `{"mode":"usb"}` 或 `{"mode":"wifi"}`，不绕过存储所有权及安全弹出检查。

状态新增 `awaiting_eject`、`file_leases`。网页展开显示全部屏幕设置，并额外提供文件操作、配网、密码管理、OTA 和日志；设置页提供 USB 枚举/挂起、供电确认、文件占用、OLED 就绪与错误码。


## v1.8.0 共享位置

`GET /api/config` 新增 `smb: {share_name, directory}`。`GET /api/status` 中 `smb_share` 与 `smb_directory` 表示已保存的共享名称和卡内目录。用户名仍为 esp32。

`POST /api/smb/config` 接收 `{"share_name":"Photos_2026","directory":"/资料/照片"}`，需要登录及 CSRF。共享名称限 1–31 个 ASCII 英文、数字、横线、下划线；目录为规范卡内路径，最多 120 UTF-8 字节，根目录 `/` 可用，拒绝相对路径、点段、反斜杠及 FAT 非法名称。保存前获取存储占用并验证目录存在且为目录。

保存到独立 NVS 键 smb_config，失败保持原内存配置。服务任务检测变化后自行退出，释放文件句柄及存储占用；主控制任务按新配置重启共享。关闭共享时也可保存位置，稍后启用时采用新配置；显示屏和网页均使用配置后的共享名称。

目录选择器复用 `/api/files?path=...&offset=...` 的分页接口，只显示目录，不忽略含目录之前的文件分页。服务现支持所选目录下的子目录浏览、创建、重命名和删除（删除空目录）；已移除 1 MiB 人为写入上限，但 SMB 文件访问仍受 32 位 VFS `off_t` 限制，单文件最大约 2 GiB。

## v1.9.0 OLED 与显示接口精简

显示由 ST7735S 160×80 彩色 TFT 改为 SH1106 128×64 单色 I2C OLED（SCL=IO11、SDA=IO21、地址 0x3C）。

- `GET /api/config` 的 `display` 只返回 `rotation`、`brightness`、`mirror_x`、`mirror_y`、`invert`、`calibrated`；`x_offset`、`y_offset`、`bgr`、`dark_theme` 不再出现在接口中。
- `POST /api/display` 只接受上述整数/布尔字段；旧字段被忽略，固件始终把偏移置 0、色序置 false。
- `POST /api/backlight` 已移除，改用 `POST /api/brightness`（同样要求登录和 CSRF）。亮度按面板对比度生效，0–100% 线性映射到寄存器 0–255。
- `GET /api/status` 的背光字段换为 `display_level`、`display_contrast`、`display_ready`、`display_on`、`display_error`。
- NVS 布局保持不变以兼容旧配置；schema 升到 6，旧配置迁移到 0°/100%/无镜像/无反色，Wi-Fi 与设备密码保留（schema 5 起用户修改的密码不重置）。
