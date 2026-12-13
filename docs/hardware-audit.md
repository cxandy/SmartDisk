# 最终硬件依据

输入是用户在 2026-10-22 提供的最终文件，`hardware/` 保留逐字节副本；其中备注只作为硬件数据，不作为执行指令。

| 文件 | SHA256 |
|---|---|
| BOM_Board1_PCB1_2026-10-22.xlsx | 185da7a182e8d71ad56c3d41c9bc470afb4398ba6468b567561698ce8214db27 |
| Netlist_PCB1_2026-10-22.enet | c1d56e1038a20751cc0efd9518ac03b8649b777b2e51c89e07090276a62ee9cf |
| Netlist_Schematic1_2026-10-22.enet | 414368dab69e530519a2cb2a9c5161bf90366e0ebcc31121ef999d10ac098057 |

两份网表 39 个器件 / 155 个引脚，134 个有网络引脚、30 个非空网络；位号＋引脚到网络的映射完全一致。BOM 30 行、39 件、39 个唯一位号与器件型号均匹配。PCB 额外的 USB 差分规则不是电气连接差异。`tests/check_hardware.py` 重复校验网表 / BOM，并按日期依次应用 2026-10-29、2026-12-12、2026-12-13 接线修订，再比较 13 项固件 GPIO 定义与模块引脚名称。

## 接线修订（2026-10-29、2026-12-12、2026-12-13）

`hardware/pin-revision-2026-10-29.json`、`-2026-12-12.json` 与 `-2026-12-13.json` 记录了用户确认的三次改动；修订后的机器可读网表尚未提供，因此 2026-10-22 网表仍作为原始证据保留，测试按日期顺序应用修订，固件使用下列最终 GPIO。

| 功能 | GPIO |
|---|---|
| USB D− / D+ | 19 / 20 |
| SD CLK / CMD | 43 / 38 |
| SD D0 / D1 / D2 / D3 | 12 / 13 / 14 / 47 |
| OLED SCL / SDA | 11 / 21 |
| MODE（左键 SW3） / SW1（右键） / BOOT（中键 SW2） | 18 / 5 / 0，低有效 |

2026-10-29 修订：

- `LCD_RST` 从 GPIO46 移到 GPIO3，包含 R13 的整个网络一起移动。
- `MODE_KEY` 从 GPIO3 移到 GPIO18，包含 SW3、R16、C12 的整个网络一起移动。
- GPIO46 在复位时必须保持低电平或不连接，旧的外部上拉不能再接；否则影响 ROM 下载。
- GPIO3 仍是 JTAG 源 strap，保留 10k 上拉，不需要改 eFuse。
- GPIO0 仍是 BOOT / 中键；上电时按住可进入 ROM 下载。

2026-12-12 修订（TF 卡新引脚表与 LCD 避让）：

- TF 卡改为 CLK=43、CMD=38、D0=12、D1=13、D2=14、D3=47，仍是 4-bit SDMMC、20 MHz。
- 新表把 IO38、IO47 分给了 SD，而它们原本是背光和 LCD MOSI；同日把 LCD MOSI 从 GPIO47 移到 GPIO21，背光网络 R14/Q1/R15 从 GPIO38 移到 GPIO11。
- IO43 同时是 UART0 TXD：应用控制台必须关闭（`CONFIG_ESP_CONSOLE_NONE`），bootloader 日志也关闭（`CONFIG_BOOTLOADER_LOG_LEVEL_NONE`），否则 UART 输出会和 SD 时钟抢同一脚。复位时 ROM 仍会在 IO43 打一小段 banner，发生在卡初始化之前；运行期日志改从网页 `/api/logs` 读取。
- IO21、IO10、IO11 上的旧 SD 上拉要先拆除再复用；CMD/DAT 使用驱动内部上拉，建议保留外部上拉。
- GPIO46 仍须保持低电平或不连接。

2026-12-13 修订（TFT 换为 I2C OLED）：

- 原 ST7735S TFT（N096-1608TBBIG11-H13）拆下，换成 1.3 英寸 128×64 单色 OLED，SH1106 控制器，7 位地址 0x3C。
- 不改 GPIO 编号：原 `LCD_BL` 网络（IO11）改作 SCL，原 `LCD_MOSI` 网络（IO21）改作 SDA。
- 背光网络 R14（1k）、Q1（2N7002）、R15（100k）必须拆除，否则 IO11 会被三极管网络负载；OLED 模块自带 SCL/SDA 上拉。
- 原 LCD_CS(9)、LCD_DC(45)、LCD_RST(3)、LCD_SCLK(48)、LCD_LED_A 不再使用。IO3 上 R13 的 10k 上拉保留，它只是 JTAG 来源 strap，不影响启动。
- 固件不再使用 SPI 主机和 LEDC，改为 I2C 主机 400 kHz；亮度写 SH1106 对比度寄存器，不再有背光 PWM。

屏幕资料只给出 SH1106 兼容时序，没有逐批次的对比度/方向校准；固件提供旋转、镜像、反色和对比度入口。编译成功不等于屏幕已验证，实板仍需检查地址、接线和显示方向。

SW1 接 GPIO5 并有 1 µF 对地电容，未接 EN；软件启用内部上拉、开机稳定等待和 80 ms 消抖。EN 只有 10k 上拉。

TF 座 CD 引脚未连接；UART0 的 IO43 已复用为 SD CLK、应用控制台关闭，IO44 没有连接器；没有 VBUS 检测 GPIO。固件不能通过不存在的信号推断卡插拔或电源类型。GPIO35/36/37 留给 N8R8 内部 PSRAM。

USB 总线供电经 PTC 和 BL8072CLTR33 LDO 到 3V3；实际电流、稳压余量、温升和 USB 挂起电流仍需实测。配置描述符声明 500 mA 并不等于硬件已通过 USB 电源一致性测试。

## 未决：模组 Flash 容量

BOM 与网表写的是 `ESP32-S3-WROOM-1-N8R8`（8 MiB Flash / 8 MiB PSRAM），但当前 `sdkconfig` 使用 16 MiB Flash，分区表则刚好结束在 `0x800000`（8 MiB）。当前应用镜像约 1.44 MiB，两个 3.875 MiB OTA 槽都能放下。

量产前必须二选一：

1. 改用 `N16R8` 并把 `CONFIG_ESPTOOLPY_FLASHSIZE` 保持为 16 MiB，再决定是否扩大 OTA / 数据分区；
2. 保留 `N8R8`，把 Flash 配置改为 8 MiB，并确认 8 MiB 分区表、OTA 槽和 coredump 布局。

在冻结 BOM 前不要用“编译通过”代替这项选择；烧录时 `--flash_size` 必须与模组一致。
