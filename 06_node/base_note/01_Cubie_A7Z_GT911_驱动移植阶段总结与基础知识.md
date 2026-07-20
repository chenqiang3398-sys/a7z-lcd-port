# Cubie A7Z GT911 驱动移植阶段总结与基础知识

> 项目硬件：Radxa Cubie A7Z（Allwinner A733）  
> 屏幕模块：Luckfox 3.5-RPi-LCD-CTP  
> 显示控制器：ST7796S，320×480，SPI  
> 触摸控制器：GT911，I²C  
> 板端系统：Debian GNU/Linux 11，Linux 5.15.147-21-a733  
> PC 环境：Windows，通过 SSH 操作板卡，通过 Xftp 传输文件  
> 当前阶段结论：GT911 已识别、IRQ 已修复、`evtest` 可收到触摸事件；ST7796S 显示点亮仍属于下一阶段。

---

## 1. 本阶段做了什么

本阶段没有直接编写新的内核驱动，而是先完成以下基础工作：

1. 采集板卡系统、内核、设备树、设备节点和启动文件基线。
2. 确认 Cubie A7Z 上屏幕所使用的 SPI、I²C 和 GPIO。
3. 启用 TWI7，使 GT911 出现在 I²C 总线 7 上。
4. 使用 Linux 内核已有的 Goodix 驱动识别 GT911。
5. 定位并修复 GT911 无触摸事件的问题。
6. 确认问题来自设备树缺少 IRQ 描述，而不是触摸芯片损坏。
7. 修复第三方 Overlay 已安装、但未进入 U-Boot 实际加载列表的问题。
8. 保留 SPI1 spidev，为下一阶段用户态点亮 ST7796S 做准备。

这里最重要的方法论是：

> 先验证总线和硬件，再验证内核驱动绑定，最后验证中断和输入事件。不要在所有环节都未知时直接编写完整显示驱动。

---

## 2. PC、板卡和文件传输的职责划分

### 2.1 Windows PC

Windows 侧主要负责：

- 保存项目文件；
- 编辑 DTS、C、Python 和笔记；
- 使用 Git 管理修改；
- 后续通过 WSL、Docker Dev Container 编译 A733 内核；
- 使用 Xftp 与板卡交换文件。

当前项目目录：

```text
a7z-lcd-port/
├── 00_baseline/       系统和内核基线
├── 01_dts/            运行设备树及分析结果
├── 02_overlay/        DTS/DTBO
├── 03_userspace/      后续 ST7796S 用户态程序
├── 04_packages/       后续内核 Debian 包
├── 05_logs/           板端测试日志
├── 06_node/           原始路线笔记
├── 06_note/           阶段总结和 Bug 笔记
└── backup/            启动配置备份
```

### 2.2 Cubie A7Z 板卡

板卡负责：

- 加载设备树和 Overlay；
- 运行目标内核及驱动；
- 使用 `i2cdetect`、`gpioinfo`、`evtest` 等工具验证硬件；
- 生成 `dmesg`、运行设备树和输入事件日志；
- 最终安装和运行显示驱动。

板端工作目录：

```text
/home/radxa/a7z-lcd-port/
```

### 2.3 SSH 与 Xftp

SSH 用于执行 Linux 命令，Xftp 用于文件传输。

推荐流程：

```text
Windows 编辑文件
        ↓
Xftp 上传到 /home/radxa/a7z-lcd-port/
        ↓
SSH 编译、安装、重启、测试
        ↓
板端生成日志
        ↓
Xftp 下载到 Windows 项目目录
```

不要使用 Xftp 直接覆盖 `/boot`。更安全的方法是先上传到用户目录，再通过 SSH 使用 `sudo` 安装。

DTBO、DEB 和压缩包必须以二进制方式传输；DTS、Shell 和 Python 文件推荐使用 UTF-8、LF 换行。

---

## 3. Linux 驱动开发中需要理解的层次

这块屏幕实际上包含两个相互独立的设备：

```text
GT911 触摸：
手指 → GT911 → I²C → Goodix 驱动 → Linux input → /dev/input/eventX

ST7796S 显示：
应用画面 → DRM/framebuffer → ST7796S 驱动 → SPI → LCD 像素

背光：
用户设置 → backlight/PWM/GPIO → LCD_PWM → LED 背光
```

因此会出现以下完全正常的情况：

- 触摸可被识别，但屏幕没有画面；
- 背光亮了，但屏幕仍然全黑或全白；
- `/dev/input/eventX` 已存在，但 IRQ 失败导致没有触摸事件；
- I²C 能扫描到地址，但设备树没有节点，驱动仍不会自动绑定；
- DTBO 文件放进 `/boot/dtbo`，但没有加入启动列表，运行设备树仍不会变化。

驱动调试必须分别验证每一层。

---

## 4. 本项目中的关键硬件资源

### 4.1 GT911

| 信号 | A733 引脚 | 物理引脚 | 作用 |
|---|---|---:|---|
| TP_SDA | PJ23 | Pin 3 | I²C 数据 |
| TP_SCL | PJ22 | Pin 5 | I²C 时钟 |
| TP_INT | PB0 | Pin 7 | 触摸中断 |
| TP_RST | PB1 | Pin 11 | 芯片复位 |
| 5V | 5V | Pin 2/4 | 模块供电 |
| GND | GND | 多个 | 公共地 |

GT911 本次使用：

```text
I²C 控制器：TWI7
Linux 设备：/dev/i2c-7
I²C 地址：0x5d
内核驱动：goodix
```

### 4.2 ST7796S

| 信号 | A733 引脚 | 物理引脚 | 作用 |
|---|---|---:|---|
| SPI1_CS0 | PD10 | Pin 24 | 片选 |
| SPI1_CLK | PD11 | Pin 23 | SPI 时钟 |
| SPI1_MOSI | PD12 | Pin 19 | 像素/命令数据 |
| SPI1_MISO | PD13 | Pin 21 | SPI 读回，可选 |
| LCD_PWM | PB5 | Pin 12 | 背光控制 |

LCD 的 DC、RESET 最终应以 Cubie A7Z 原理图、Radxa 引脚文档和实际 Overlay 为准，不能只根据其他平台 Demo 中的 GPIO 编号照抄。

---

## 5. 基线信息及其意义

采集到的内核版本：

```text
Linux 5.15.147-21-a733
架构：aarch64
```

重要内核配置：

```text
CONFIG_TOUCHSCREEN_GOODIX=m
CONFIG_I2C=y
CONFIG_I2C_CHARDEV=y
CONFIG_SPI=y
CONFIG_SPI_SPIDEV=y
CONFIG_GPIOLIB=y
CONFIG_DRM=y
CONFIG_DRM_MIPI_DBI=m
CONFIG_DRM_FBDEV_EMULATION=y
CONFIG_BACKLIGHT_PWM=y
```

其中：

- `=y` 表示功能直接编进内核；
- `=m` 表示编译为可加载模块；
- Goodix 为模块，因此可以使用 `modprobe goodix` 加载；
- SPI spidev 已内建，但还需要设备树启用 SPI 控制器及 spidev 子节点；
- DRM MIPI-DBI 已存在，为后续 ST7796S TinyDRM 驱动提供基础设施。

### 5.1 为什么必须保存内核版本

内核模块与目标内核必须匹配。单独从其他系统复制 `.ko`，常会出现：

```text
Invalid module format
```

原因可能包括：

- `uname -r` 不一致；
- vermagic 不一致；
- 内核配置不一致；
- `CONFIG_MODVERSIONS` 不一致；
- 编译器或符号版本不一致。

后续应安装同一次构建生成的内核、模块和 DTB/Overlay 包，而不是只复制单个 `.ko`。

---

## 6. 设备树和 Overlay 基础知识

### 6.1 设备树的作用

设备树用于告诉内核：

- 硬件设备存在于哪个总线上；
- 设备地址是多少；
- 使用哪些 GPIO；
- 中断来自哪里；
- 时钟、复位、供电和 pinmux 如何配置；
- 应由哪个驱动匹配。

驱动通过 `compatible` 与节点匹配。例如：

```dts
compatible = "goodix,gt911";
```

Goodix 驱动匹配成功后，才会对这个 I²C 设备执行 `probe`。

### 6.2 DTS、DTB 和 DTBO

```text
DTS   可阅读、可编辑的设备树源码
DTB   完整设备树二进制
DTBO  叠加到基础 DTB 上的 Overlay 二进制
```

编译 Overlay：

```bash
dtc -@ -I dts -O dtb \
    -o output.dtbo \
    input.dts
```

`-@` 会生成符号和 fixup 信息，使 `&twi7`、`&pio` 等引用能在加载时解析。

### 6.3 `0xffffffff` 是否表示文件损坏

反编译未加载的 DTBO 时，可能看到：

```dts
target = <0xffffffff>;
interrupt-parent = <0xffffffff>;
```

这通常不是损坏，而是待重定位的 phandle。加载 Overlay 时，`__fixups__` 会把它替换成基础设备树中真正的 phandle。

### 6.4 “文件存在”不等于“Overlay 已生效”

必须区分：

```text
DTBO 已复制到 /boot/dtbo
             ≠
DTBO 已被 U-Boot 加载
             ≠
节点已出现在运行设备树
             ≠
驱动已成功 probe
```

最可靠的检查方法：

```bash
sudo dtc -I fs -O dts \
    -o running.dts \
    /sys/firmware/devicetree/base
```

然后在 `running.dts` 中搜索目标节点。

---

## 7. I²C 基础和本次验证过程

### 7.1 I²C 地址扫描

TWI7 对应：

```text
/dev/i2c-7
```

扫描命令：

```bash
sudo i2cdetect -y 7
```

本次屏幕未连接时全部显示：

```text
--
```

屏幕连接后出现：

```text
0x5d
```

这证明：

- GT911 已供电；
- PJ22/PJ23 pinmux 正确；
- SDA/SCL 接线基本正确；
- 芯片在 `0x5d` 应答。

如果显示：

```text
UU
```

通常表示该地址已经被内核驱动占用。

### 7.2 `i2cdetect` 中大量 ACK 错误

Allwinner TWI 驱动在扫描不存在的地址时会打印类似：

```text
Address + Read bit transmitted, ACK not received
xfer failed
```

这是扫描空地址产生的日志。只要目标地址 `0x5d` 能正常应答，就不能仅凭这些日志判断 I²C 总线损坏。

调试时应使用有针对性的过滤：

```bash
sudo dmesg -T | grep -Ei 'goodix|gt911|7-005d'
```

避免使用过宽的 `tail -150` 后把扫描噪声误认为核心错误。

---

## 8. Goodix 驱动识别过程

加载模块：

```bash
sudo modprobe goodix
```

成功读取芯片后日志：

```text
Goodix-TS 7-005d: ID 911, version: 1060
input: Goodix Capacitive TouchScreen ...
```

检查输入设备：

```bash
grep -nEi -C 6 \
    'Goodix|TouchScreen' \
    /proc/bus/input/devices
```

本次生成：

```text
/dev/input/event6
```

注意：event 编号不是固定 ABI，重启或设备枚举顺序变化后可能变成其他编号。脚本中不应永远硬编码 `event6`，应按设备名称或 `/dev/input/by-path` 查找。

---

## 9. Linux input 和 `evtest`

运行：

```bash
sudo evtest
```

选择：

```text
Goodix Capacitive TouchScreen
```

进入：

```text
Testing ... (interrupt to exit)
```

表示 `evtest` 正在等待输入事件，并非程序卡死。此时应直接触摸屏幕，不需要输入 `y`。使用 `Ctrl+C` 退出。

正常触摸事件包括：

```text
ABS_MT_TRACKING_ID
ABS_MT_POSITION_X
ABS_MT_POSITION_Y
BTN_TOUCH
SYN_REPORT
```

本次驱动最初注册了输入设备，并报告坐标范围：

```text
X: 0～319
Y: 0～479
最多 5 个触点
```

但触摸时没有任何事件，说明问题位于“输入设备注册之后、触摸事件上报之前”。结合日志最终定位到 IRQ。

---

## 10. GPIO 与 IRQ 基础

### 10.1 GPIO line

用户态 `gpioinfo` 中 PB5 对应：

```text
PB5 = 1 × 32 + 5 = line 37
```

检查结果：

```text
line 37: "PIN_12" "gpioset" output active-high [used]
```

含义：

- 物理 Pin 12；
- 当前为输出；
- 当前是高电平；
- 被 `gpioset` 进程占用；
- `[used]` 是正常占用状态。

临时控制背光：

```bash
sudo gpioset -m wait gpiochip0 37=1
```

该命令保持运行时 GPIO 保持高电平，`Ctrl+C` 后可能释放。背光亮只说明 LED 背光路径工作，不代表 ST7796S 已收到初始化命令。

### 10.2 GPIO 和中断不是一回事

`irq-gpios` 告诉驱动哪个 GPIO 与 IRQ 信号连接；但部分内核/驱动还需要标准设备树中断描述：

```dts
interrupt-parent = <&pio>;
interrupts = <1 0 2>;
```

A733 主 GPIO 中断格式为：

```text
<GPIO bank, bank 内 pin, 触发类型>
```

PB0 下降沿：

```text
bank = 1
pin = 0
IRQ_TYPE_EDGE_FALLING = 2
```

即：

```dts
interrupts = <1 0 2>;
```

---

## 11. 本次 GT911 Overlay 修复

原 Overlay 节点：

```dts
gt911@5d {
    compatible = "goodix,gt911";
    reg = <0x5d>;
    irq-gpios = <&pio 1 0 1>;
    reset-gpios = <&pio 1 1 1>;
};
```

问题是缺少：

```dts
interrupt-parent
interrupts
```

最终修正版逻辑：

```dts
/dts-v1/;
/plugin/;

/ {
    fragment@0 {
        target = <&twi7>;

        __overlay__ {
            luckfox_gt911: gt911@5d {
                compatible = "goodix,gt911";
                reg = <0x5d>;

                interrupt-parent = <&pio>;
                interrupts = <1 0 2>;

                irq-gpios = <&pio 1 0 1>;
                reset-gpios = <&pio 1 1 1>;

                touchscreen-size-x = <320>;
                touchscreen-size-y = <480>;
                status = "okay";
            };
        };
    };
};
```

修正版文件：

```text
02_overlay/sun60iw2p1-luckfox-gt911-fixed.dts
```

编译：

```bash
dtc -@ -I dts -O dtb \
    -o sun60iw2p1-luckfox-gt911-fixed-v2.dtbo \
    sun60iw2p1-luckfox-gt911-fixed.dts
```

---

## 12. U-Boot 实际加载列表

系统提示：

```text
uEnv.txt has been retired
```

因此本系统不能再以 `uEnv.txt` 作为 Overlay 是否生效的判断依据。实际启动配置位于：

```text
/boot/extlinux/extlinux.conf
```

其中真正决定启动时加载哪些 Overlay 的是：

```text
fdtoverlays ...
```

本次 rsetup 虽然已安装并勾选修正版，但 `extlinux.conf` 中实际只有：

```text
sun60iw2p1-spi1-spidev.dtbo
sun60iw2p1-twi7.dtbo
```

没有 GT911 fixed-v2，所以运行设备树中没有 `gt911@5d`。

加入修正版后，正确顺序：

```text
fdtoverlays \
 /boot/dtbo/sun60iw2p1-spi1-spidev.dtbo \
 /boot/dtbo/sun60iw2p1-twi7.dtbo \
 /boot/dtbo/sun60iw2p1-luckfox-gt911-fixed-v2.dtbo
```

顺序上先启用 TWI7，再向 TWI7 添加 GT911 节点。

本次为了验证，直接修改了自动生成的 `extlinux.conf`。这能证明 Overlay 和 IRQ 修复正确，但未来运行：

```bash
sudo u-boot-update
```

可能重新生成该文件并覆盖手动修改。后续还需要查明 rsetup/u-boot-update 的持久配置来源，把 fixed-v2 正式加入生成配置。

---

## 13. Overlay 验证的标准流程

以后每次修改 Overlay，都按以下层次检查。

### 第一层：文件存在

```bash
find /boot/dtbo -maxdepth 1 -type f -iname '*gt911*' -ls
```

### 第二层：启动配置引用

```bash
grep -n 'fdtoverlays' /boot/extlinux/extlinux.conf
```

### 第三层：运行设备树包含节点

```bash
sudo dtc -I fs -O dts \
    -o running.dts \
    /sys/firmware/devicetree/base

grep -nEi -A 20 -B 5 \
    'gt911@5d|goodix,gt911' \
    running.dts
```

### 第四层：总线设备实例化

```bash
ls -la /sys/bus/i2c/devices/7-005d
```

### 第五层：驱动绑定

```bash
ls -l /sys/bus/i2c/devices/7-005d/driver
```

### 第六层：功能验证

```bash
sudo evtest
```

只有六层全部通过，才能宣布触摸驱动阶段完成。

---

## 14. SPI1 和显示阶段的当前状态

当前选择保留：

```text
SPI1 spidev：启用
TWI7：启用
GT911 fixed IRQ：启用
旧 ST7796S/fbtft Overlay：停用
```

原因是旧 ST7796S 节点和 spidev 都使用 SPI1 CS0，不能同时启用。

检查：

```bash
ls -l /dev/spidev*
```

下一阶段应：

1. 确认实际 `/dev/spidevX.0`。
2. 确认 LCD DC、RESET、PWM 的真实 GPIO。
3. 从 4 MHz 开始运行用户态 ST7796S 初始化程序。
4. 依次显示红、绿、蓝、白、黑。
5. 验证 RGB/BGR、RGB565 字节序和 MADCTL。
6. 连续刷新并逐步提高到 8、12、24 MHz。
7. 用户态点屏稳定后，再开发 TinyDRM/MIPI-DBI 内核驱动。

屏幕目前没有画面不影响 GT911 阶段验收，因为显示和触摸是两个独立控制器。

---

## 15. 本阶段验收结论

| 项目 | 结果 |
|---|---|
| TWI7 pinmux | 通过 |
| `/dev/i2c-7` | 通过 |
| GT911 地址 `0x5d` | 通过 |
| Goodix 驱动匹配 | 通过 |
| GT911 ID 911/version 1060 | 通过 |
| 输入设备注册 | 通过 |
| 坐标范围 320×480 | 通过 |
| PB0 中断描述 | 已修复 |
| `evtest` 触摸事件 | 通过 |
| ST7796S 显示 | 下一阶段 |
| PWM 背光框架 | 后续正式化 |

---

## 16. 给初学者的调试原则

1. 不要把“背光亮”当成“显示驱动成功”。
2. 不要把“出现 event 设备”当成“触摸事件一定正常”。
3. 不要把“DTBO 在 `/boot`”当成“Overlay 已加载”。
4. 不要把“`i2cdetect` 看见地址”当成“驱动已绑定”。
5. 不要一次修改总线、GPIO、中断、驱动和 GUI 五个层次。
6. 每次只改变一个变量，并保存重启前后的日志。
7. 始终保留旧内核和 `/boot` 备份。
8. 运行设备树比原始 DTS 更能代表内核实际看见的硬件。
9. `dmesg` 中要找第一条真正的失败日志，不要被后续连带错误干扰。
10. 先证明硬件和总线，再写正式内核驱动。

