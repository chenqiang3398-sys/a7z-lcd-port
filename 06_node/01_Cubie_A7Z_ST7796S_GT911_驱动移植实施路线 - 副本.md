# 01_Cubie_A7Z_ST7796S_GT911_驱动移植实施路线

> 适用硬件：Radxa Cubie A7Z（Allwinner A733）  
> 目标屏幕：Luckfox 3.5-RPi-LCD-CTP  
> 显示控制器：ST7796S，320×480，4-wire SPI  
> 触摸控制器：GT911，I²C  
> 当前环境：Cubie A7Z 已安装 Debian，PC 已可通过 SSH 登录板卡  
> 推荐内核路线：GT911 使用现有 Goodix 驱动；ST7796S 新增 TinyDRM/MIPI-DBI 专用驱动

---

## 1. 项目目标

完成以下功能：

1. Cubie A7Z 的 40Pin 接口正确复用为 SPI、I²C、GPIO 和 PWM。
2. 通过 SPI1 驱动 ST7796S 显示控制器。
3. 通过 I²C 驱动 GT911 电容触摸控制器。
4. Linux 启动后自动注册显示设备和触摸输入设备。
5. 最终能够显示 Linux GUI、Qt/LVGL 应用或自定义界面。
6. 支持屏幕旋转、触摸坐标映射和背光亮度调节。
7. 保留原有内核作为回退项，避免驱动调试导致系统无法启动。

---

## 2. 总体技术路线

本项目不要直接复制树莓派的 `.ko`、`.dtbo` 或 `config.txt` 配置。

推荐分成六个阶段：

```text
阶段 0：采集系统基线并备份
        ↓
阶段 1：确认 A7Z 引脚、SPI/I²C 控制器和设备树节点
        ↓
阶段 2：启用 SPI1、I²C、GPIO，优先调通 GT911
        ↓
阶段 3：用用户态程序点亮 ST7796S
        ↓
阶段 4：在 PC 上编译 A733 内核和 ST7796S TinyDRM 驱动
        ↓
阶段 5：安装内核包和设备树 Overlay
        ↓
阶段 6：配置桌面、触摸旋转、PWM 背光和开机启动
```

### 为什么这样安排

- GT911 已被当前 A733 5.15 内核中的 `goodix.c` 支持，主要工作是设备树和引脚配置。
- 当前 A733 内核有 TinyDRM 和 `DRM_MIPI_DBI` 基础设施，但没有 ST7796S 专用驱动。
- 先用用户态程序点亮屏幕，可以将“硬件接线问题”和“内核驱动问题”分开。
- 正式驱动使用 TinyDRM，比直接移植树莓派预编译模块或新增旧式 fbtft 驱动更适合后续桌面和 DRM/KMS 集成。
- 内核在 PC 的 Radxa Dev Container 中编译，板卡只负责运行、安装和测试。

---

## 3. 硬件引脚对应关系

### 3.1 屏幕与 Cubie A7Z 的对应关系

| 屏幕物理引脚 | 屏幕信号 | Cubie A7Z 引脚 | A733 信号 | 用途 |
|---:|---|---|---|---|
| 2、4 | 5V | 2、4 | 5V | 屏幕供电 |
| 3 | TP_SDA | 3 | PJ23 / TWI | GT911 I²C SDA |
| 5 | TP_SCL | 5 | PJ22 / TWI | GT911 I²C SCL |
| 7 | TP_INT | 7 | PB0 | GT911 中断 |
| 11 | TP_RST | 11 | PB1 | GT911 复位 |
| 12 | LCD_PWM | 12 | PB5 / PWM0-1 | 背光控制 |
| 13 | LCD_RST | 13 | PL6 | ST7796S 复位 |
| 15 | LCD_DC | 15 | PL7 | 数据/命令选择 |
| 19 | MOSI | 19 | PD12 / SPI1_MOSI | SPI 数据输出 |
| 21 | MISO | 21 | PD13 / SPI1_MISO | SPI 数据输入 |
| 23 | SCLK | 23 | PD11 / SPI1_CLK | SPI 时钟 |
| 24 | CE0 | 24 | PD10 / SPI1_CS0 | SPI 片选 |
| 6、9、14、20、25 | GND | 对应 GND | GND | 地 |

### 3.2 GPIO line 参考

根据 Radxa A7Z 文档中的 GPIO 计算方式：

| 信号 | GPIO 芯片 | line offset |
|---|---|---:|
| PB0 / TP_INT | `/dev/gpiochip0` | 32 |
| PB1 / TP_RST | `/dev/gpiochip0` | 33 |
| PB5 / LCD_PWM | `/dev/gpiochip0` | 37 |
| PL6 / LCD_RST | `/dev/gpiochip1` | 6 |
| PL7 / LCD_DC | `/dev/gpiochip1` | 7 |

注意：

1. GPIO line 编号只适用于用户态 GPIO 测试。
2. 设备树中应使用 GPIO 控制器 phandle、bank 和 pin 编号，不能直接填 Linux 全局 GPIO 数字。
3. 在对应引脚被 pinctrl 切换为 SPI、I²C 或 PWM 后，不应再从用户态强行占用该引脚。
4. 首次接线必须确认屏幕 Pin 1 与 A7Z Pin 1 的方向。

---

## 4. 项目目录规划

### 4.1 板端目录

通过 SSH 登录 A7Z 后执行：

```bash
mkdir -p ~/a7z-lcd-port/{00_baseline,01_dts,02_overlay,03_userspace,04_packages,05_logs,backup}
cd ~/a7z-lcd-port
```

建议目录结构：

```text
~/a7z-lcd-port/
├── 00_baseline/       # 系统、内核、设备树基线信息
├── 01_dts/            # 当前运行设备树及分析结果
├── 02_overlay/        # 自定义 DTS/DTBO
├── 03_userspace/      # 用户态 SPI 显示测试程序
├── 04_packages/       # PC 编译后传入的 deb 包
├── 05_logs/           # dmesg、DRM、I²C、输入设备日志
└── backup/            # /boot 和关键配置备份
```

### 4.2 PC 端目录

在 PC 上建立：

```text
A7Z_LCD_Workspace/
├── linux-a733/        # Radxa A733 内核仓库
├── board-data/        # 从 A7Z 复制回来的基线文件
├── patch/             # ST7796S 驱动补丁
├── overlay/           # 设备树 Overlay
└── output-debs/       # 编译结果
```

---

# 第一部分：板端基线采集

## 5. 安装板端工具

通过 SSH 在 A7Z 上执行：

```bash
sudo apt update

sudo apt install -y \
    git \
    wget \
    unzip \
    device-tree-compiler \
    i2c-tools \
    gpiod \
    evtest \
    libinput-tools \
    python3 \
    python3-pip \
    python3-spidev \
    python3-smbus2 \
    python3-pil \
    python3-periphery
```

如果 Debian 软件源没有 `python3-periphery`：

```bash
sudo apt install -y python3-pip
python3 -m pip install --user python-periphery
```

检查工具：

```bash
dtc --version
i2cdetect -V
gpioinfo --version
python3 -c "import spidev; print('spidev OK')"
python3 -c "from periphery import GPIO; print('python-periphery OK')"
```

---

## 6. 采集系统信息

执行：

```bash
cd ~/a7z-lcd-port/00_baseline

date | tee date.txt

uname -a | tee uname-a.txt
uname -r | tee uname-r.txt

cat /etc/os-release | tee os-release.txt
dpkg --print-architecture | tee architecture.txt

tr -d '\0' < /proc/device-tree/model | tee board-model.txt
printf '\n' >> board-model.txt

cat /proc/cmdline | tee cmdline.txt

lsblk -f | tee lsblk.txt
df -h | tee df-h.txt

dpkg -l | tee dpkg-list.txt
```

采集启动文件：

```bash
sudo find /boot -maxdepth 4 -type f \
    \( -name "*.dtb" -o -name "*.dtbo" -o -name "extlinux.conf" \
       -o -name "uEnv.txt" -o -name "armbianEnv.txt" \
       -o -name "config.txt" -o -name "vmlinuz*" \
       -o -name "initrd*" -o -name "Image*" \) \
    | sort | tee boot-files.txt
```

采集设备节点：

```bash
{
    echo "===== SPI ====="
    ls -l /dev/spidev* 2>&1 || true

    echo "===== I2C ====="
    ls -l /dev/i2c-* 2>&1 || true
    i2cdetect -l 2>&1 || true

    echo "===== GPIO ====="
    ls -l /dev/gpiochip* 2>&1 || true

    echo "===== DRM ====="
    ls -l /dev/dri 2>&1 || true

    echo "===== FRAMEBUFFER ====="
    ls -l /dev/fb* 2>&1 || true
} | tee device-nodes.txt
```

采集内核配置：

```bash
if [ -f /proc/config.gz ]; then
    zcat /proc/config.gz > kernel-config.txt
elif [ -f "/boot/config-$(uname -r)" ]; then
    cp "/boot/config-$(uname -r)" kernel-config.txt
else
    echo "未找到当前内核 config" | tee kernel-config.txt
fi
```

检查相关选项：

```bash
grep -E \
'CONFIG_(SPI|SPI_SPIDEV|I2C|I2C_CHARDEV|GPIOLIB|PWM|BACKLIGHT_PWM|TOUCHSCREEN_GOODIX|DRM|DRM_MIPI_DBI|TINYDRM|FB_TFT)' \
kernel-config.txt | tee kernel-config-lcd-related.txt
```

理想情况下至少应看到：

```text
CONFIG_SPI=y 或 m
CONFIG_SPI_SPIDEV=y 或 m
CONFIG_I2C=y
CONFIG_I2C_CHARDEV=y 或 m
CONFIG_GPIOLIB=y
CONFIG_TOUCHSCREEN_GOODIX=y 或 m
CONFIG_DRM=y
CONFIG_DRM_MIPI_DBI=y 或 m
```

---

## 7. 导出当前运行设备树

执行：

```bash
cd ~/a7z-lcd-port/01_dts

sudo dtc \
    -I fs \
    -O dts \
    -o running-a7z.dts \
    /sys/firmware/devicetree/base
```

如果出现 warning，一般不影响反编译结果。

查找关键控制器：

```bash
grep -nEi 'spi@|spi1|twi|i2c@|pwm@|gpio@|pinctrl' \
    running-a7z.dts \
    > controller-index.txt
```

分别查找 SPI1 和 PJ22/PJ23 相关 pinctrl：

```bash
grep -nEi -C 8 'spi1|pd10|pd11|pd12|pd13' \
    running-a7z.dts \
    > spi1-analysis.txt

grep -nEi -C 8 'pj22|pj23|twi11|twi7|twi3' \
    running-a7z.dts \
    > i2c-analysis.txt

grep -nEi -C 8 'pb0|pb1|pb5|pl6|pl7' \
    running-a7z.dts \
    > gpio-analysis.txt
```

### 本阶段必须确认

1. SPI1 控制器的设备树节点名称。
2. SPI1 对应 PD10～PD13 的 pinctrl group 名称。
3. PJ22/PJ23 可使用的 TWI 控制器节点。
4. PB0、PB1、PB5、PL6、PL7 分别属于哪个 GPIO 控制器。
5. PWM0-1 在设备树中的控制器和通道表达方式。
6. 当前启动加载 DTB 和 Overlay 的方式。
7. `rsetup` 中是否已有覆盖这些引脚的 SPI/I²C Overlay。

---

## 8. 备份启动配置

```bash
cd ~/a7z-lcd-port

sudo tar \
    --one-file-system \
    -C / \
    -czf "backup/boot-before-lcd-$(date +%Y%m%d-%H%M%S).tar.gz" \
    boot
```

备份当前运行设备树：

```bash
cp 01_dts/running-a7z.dts \
   "backup/running-a7z-before-lcd-$(date +%Y%m%d-%H%M%S).dts"
```

不要删除当前内核包，不要覆盖唯一的启动内核。

---

# 第二部分：启用 SPI、I²C 和 GPIO

## 9. 检查 rsetup Overlay

执行：

```bash
sudo rsetup
```

进入类似以下菜单：

```text
Overlay
└── Manage overlays
```

检查是否已有：

- SPI1，使用 PD10、PD11、PD12、PD13；
- 某个 TWI/I²C 控制器，使用 PJ22、PJ23；
- PWM，使用 PB5。

### 选择原则

1. 必须以物理引脚为准，不能只看到“SPI”或“I²C”名称就启用。
2. SPI 必须对应：
   - PD10 = CS0
   - PD11 = CLK
   - PD12 = MOSI
   - PD13 = MISO
3. I²C 必须对应：
   - PJ22 = SCL
   - PJ23 = SDA
4. 如果 rsetup 没有对应组合，使用自定义 Overlay。
5. 不要同时启用两个争用相同引脚的 Overlay。

启用后重启：

```bash
sudo reboot
```

重新 SSH 登录后：

```bash
ls -l /dev/spidev*
i2cdetect -l
sudo gpioinfo > ~/a7z-lcd-port/05_logs/gpioinfo-after-overlay.txt
dmesg -T | grep -Ei 'spi|i2c|twi|pinctrl|gpio' \
    | tee ~/a7z-lcd-port/05_logs/bus-after-overlay.log
```

---

## 10. 自定义 Overlay 的构建原则

如果没有合适的 rsetup Overlay，需要先创建一个只负责总线和 pinmux 的 Overlay。

建议分为两个 Overlay：

```text
a7z-lcd-bus-overlay.dts
    ├── 启用 SPI1
    ├── 配置 PD10～PD13 pinctrl
    └── 启用 PJ22/PJ23 对应 TWI

a7z-luckfox35-overlay.dts
    ├── ST7796S 节点
    ├── GT911 节点
    └── 背光节点
```

分开的优点：

- 第一阶段可以只验证总线。
- 用户态测试时不让内核显示驱动占用 SPI。
- 正式驱动完成后再安装第二个 Overlay。
- 出现问题时更容易定位和回退。

编译 Overlay：

```bash
dtc \
    -@ \
    -I dts \
    -O dtb \
    -o a7z-lcd-bus-overlay.dtbo \
    a7z-lcd-bus-overlay.dts
```

检查：

```bash
dtc \
    -I dtb \
    -O dts \
    -o /tmp/a7z-lcd-bus-overlay-check.dts \
    a7z-lcd-bus-overlay.dtbo
```

安装建议使用：

```bash
sudo rsetup
```

然后选择：

```text
Overlay
└── Install 3rd party overlay
```

不要在未确认 A7Z 启动机制前，直接把文件复制到未知的 `/boot/overlays/` 并修改启动配置。

---

# 第三部分：优先调通 GT911 触摸

## 11. I²C 总线扫描

屏幕接好并上电后，先查看总线：

```bash
i2cdetect -l
```

对全部 I²C 总线进行只读扫描：

```bash
for dev in /dev/i2c-*; do
    bus="${dev##*-}"
    echo
    echo "===== scanning i2c-$bus ====="
    sudo i2cdetect -y "$bus"
done
```

GT911 常见地址：

```text
0x5d
```

另一个可能地址：

```text
0x14
```

### 重要说明

GT911 的地址与 INT、RESET 上电时序有关。

如果扫描不到 `0x5d` 或 `0x14`，不一定表示硬件损坏，也可能是：

- I²C pinmux 没启用；
- 选错了 TWI 控制器；
- RESET 没释放；
- INT 上电电平不正确；
- I²C 上拉不正常；
- 屏幕排针方向错误；
- GT911 已被内核驱动占用，此时地址可能显示为 `UU`。

---

## 12. 检查 Goodix 驱动

```bash
grep CONFIG_TOUCHSCREEN_GOODIX \
    ~/a7z-lcd-port/00_baseline/kernel-config.txt
```

如果是模块：

```text
CONFIG_TOUCHSCREEN_GOODIX=m
```

加载：

```bash
sudo modprobe goodix
```

如果是内建：

```text
CONFIG_TOUCHSCREEN_GOODIX=y
```

不需要 `modprobe`。

检查：

```bash
lsmod | grep -i goodix || true

dmesg -T | grep -Ei 'goodix|gt911|touchscreen|input' \
    | tee ~/a7z-lcd-port/05_logs/goodix.log
```

---

## 13. GT911 设备树节点模板

以下是结构模板，不可在未确认 A733 节点标签前直接编译：

```dts
/* 示例结构：&twiX 必须替换为实际控制器标签 */
&twiX {
    status = "okay";

    touchscreen@5d {
        compatible = "goodix,gt911";
        reg = <0x5d>;

        /*
         * interrupt-parent、interrupts、
         * irq-gpios 和 reset-gpios
         * 必须根据 A733 GPIO binding 填写。
         */

        interrupt-parent = <&gpio_controller>;
        interrupts = <GT911_INT_SPEC>;

        irq-gpios = <&gpio_controller PB 0 GPIO_ACTIVE_HIGH>;
        reset-gpios = <&gpio_controller PB 1 GPIO_ACTIVE_HIGH>;

        touchscreen-size-x = <320>;
        touchscreen-size-y = <480>;

        status = "okay";
    };
};
```

注意：

1. Goodix 驱动需要能控制 INT 和 RESET，才能正确选择地址并完成复位。
2. GPIO active level 要根据当前内核 binding 和原理图确认。
3. 屏幕旋转后，可能需要：
   - `touchscreen-swapped-x-y`
   - `touchscreen-inverted-x`
   - `touchscreen-inverted-y`
4. 不要在第一次调试时同时设置多个旋转属性。
5. 先保证设备可识别，再处理坐标方向。

---

## 14. 验证触摸输入

设备树生效后：

```bash
cat /proc/bus/input/devices \
    | tee ~/a7z-lcd-port/05_logs/input-devices.txt
```

检查：

```bash
grep -nEi -C 5 'Goodix|GT911|touchscreen' \
    ~/a7z-lcd-port/05_logs/input-devices.txt
```

使用：

```bash
sudo evtest
```

选择 Goodix 触摸设备，手指点击屏幕，观察：

```text
ABS_MT_POSITION_X
ABS_MT_POSITION_Y
BTN_TOUCH
ABS_MT_TRACKING_ID
```

也可以执行：

```bash
sudo libinput list-devices
sudo libinput debug-events
```

### GT911 阶段完成标准

- `dmesg` 中没有 I²C transfer error。
- `/proc/bus/input/devices` 出现 Goodix 设备。
- `evtest` 能看到按下、移动和抬起事件。
- 坐标范围接近 320×480 或与固件报告值一致。
- 重启后设备仍可自动识别。

---

# 第四部分：用户态点亮 ST7796S

## 15. 为什么先做用户态测试

内核驱动同时涉及：

- SPI；
- GPIO；
- DRM；
- MIPI-DBI；
- 设备树；
- framebuffer；
- 桌面显示。

如果直接编写内核驱动，屏幕不亮时很难判断问题在哪。

用户态测试只验证：

1. SPI1 是否工作；
2. DC、RESET 是否正确；
3. ST7796S 初始化序列是否正确；
4. RGB565 数据是否能写入；
5. 旋转、颜色顺序和扫描方向是否正确。

---

## 16. 用户态测试期间的引脚策略

### 显示控制信号

| 信号 | 建议 |
|---|---|
| SPI MOSI/CLK/CS | 由 `/dev/spidevX.0` 控制 |
| LCD_RST / PL6 | python-periphery GPIO |
| LCD_DC / PL7 | python-periphery GPIO |
| LCD_PWM / PB5 | 首次调试先作为 GPIO 输出高 |
| MISO | 可以保留，但多数写屏流程不依赖读回 |

### 首次 SPI 频率

不要一开始就使用 48MHz。

建议：

```text
第 1 次：4 MHz
第 2 次：8 MHz
第 3 次：12 MHz
稳定后：24 MHz
最终再测试：32～48 MHz
```

屏幕亮并不代表高频稳定，应连续刷新颜色和图像，观察花屏、错位和随机噪点。

---

## 17. 确认 spidev 设备

```bash
ls -l /dev/spidev*
```

假设出现：

```text
/dev/spidev1.0
```

则：

```text
SPI_BUS=1
SPI_DEVICE=0
```

实际值必须以板端输出为准，不要固定假设为 `1.0`。

---

## 18. 不要直接运行树莓派 Demo

Luckfox 提供的 Demo 可以用于提取：

- ST7796S 初始化命令；
- MADCTL 参数；
- 色彩格式；
- 窗口设置；
- 屏幕尺寸；
- 旋转参数。

但以下部分必须重写：

- `RPi.GPIO`
- BCM GPIO 编号
- `/dev/spidev0.0`
- Raspberry Pi 的 PWM
- Raspberry Pi 的设备树加载方式

建议把 GPIO 控制替换为：

```python
from periphery import GPIO

lcd_rst = GPIO("/dev/gpiochip1", 6, "out")
lcd_dc = GPIO("/dev/gpiochip1", 7, "out")
lcd_bl = GPIO("/dev/gpiochip0", 37, "out")
```

SPI 根据实际设备修改：

```python
import spidev

spi = spidev.SpiDev()
spi.open(SPI_BUS, SPI_DEVICE)
spi.mode = 0
spi.max_speed_hz = 4_000_000
spi.bits_per_word = 8
```

---

## 19. 用户态测试程序结构

建议建立：

```text
03_userspace/
├── st7796s_commands.py
├── st7796s_gpio.py
├── st7796s_spi.py
├── test_solid_color.py
├── test_color_bars.py
├── test_image.py
└── README.md
```

初始化流程：

```text
拉低 RESET
等待 20ms
拉高 RESET
等待 120ms
发送 Software Reset
等待
发送 Sleep Out
等待 120ms
设置像素格式 RGB565
设置 MADCTL
设置 porch / power / gamma 参数
发送 Display On
设置显示窗口 0～319、0～479
写入 RGB565 像素
```

ST7796S 初始化序列必须以 Luckfox 当前屏幕 Demo 或 `st7796s.bin` 为准，不建议直接复制其他厂商 ST7796S 模块的参数。

---

## 20. 用户态显示测试顺序

### 测试 1：全屏红色

目标：

- 屏幕退出白屏或黑屏；
- 全屏颜色均匀；
- 无闪烁和明显错位。

### 测试 2：红绿蓝白黑

依次显示：

```text
红
绿
蓝
白
黑
```

检查：

- RGB/BGR 是否颠倒；
- RGB565 字节顺序是否正确；
- 是否需要 byte swap。

### 测试 3：四象限色块

检查：

- 320×480 方向；
- X/Y 是否交换；
- 列地址和页地址是否正确；
- MADCTL 旋转参数是否正确。

### 测试 4：320×480 图片

使用 Pillow：

```bash
python3 test_image.py test-320x480.png
```

### 测试 5：连续刷新

连续刷新 5～10 分钟，逐级提高 SPI 频率。

记录：

```text
频率
是否花屏
是否丢行
是否偏色
是否卡死
CPU 使用率
实际帧率
```

---

# 第五部分：PC 端内核编译环境

## 21. 为什么不建议在板卡上全量编译

A733 板端编译会：

- 占用较长时间；
- 占用较多存储；
- 增加系统卡死风险；
- 不利于版本管理；
- 不利于快速回退。

Radxa 官方推荐在 PC 上使用：

- Visual Studio Code；
- Docker；
- Dev Containers；
- `linux-a733` 仓库；
- `make deb`。

---

## 22. PC 环境准备

PC 安装：

1. Git。
2. Docker Desktop 或原生 Docker。
3. Visual Studio Code。
4. VS Code Dev Containers 扩展。
5. SSH/scp。

验证：

```bash
git --version
docker version
code --version
ssh <A7Z用户名>@<A7Z_IP>
```

---

## 23. 下载 A733 内核源码

在 PC 上执行：

```bash
mkdir -p ~/A7Z_LCD_Workspace
cd ~/A7Z_LCD_Workspace

git clone --recurse-submodules \
    https://github.com/radxa-pkg/linux-a733.git

cd linux-a733
git submodule status
```

仓库的主要结构：

```text
linux-a733/
├── src/          # Radxa A733 Linux 5.15 内核源码
├── bsp/          # Allwinner BSP
├── device-a733/  # A733 设备配置
├── debian/       # Debian 打包配置
└── Makefile
```

---

## 24. 匹配板端内核版本

板端执行：

```bash
uname -r
```

PC 端查看仓库标签：

```bash
cd ~/A7Z_LCD_Workspace/linux-a733

git fetch --tags
git tag --sort=-v:refname | head -30
```

原则：

1. 优先选择与板端当前内核包相同或最接近的正式标签。
2. 不要在未知版本之间直接复制单独的 `.ko`。
3. 驱动模块必须与目标内核的：
   - release；
   - config；
   - compiler ABI；
   - symbol version；
   - `CONFIG_MODVERSIONS`
   匹配。
4. 如果使用仓库最新版本，建议安装完整的内核、DTB 和模块 Debian 包，而不是只安装一个 `.ko`。
5. 保留旧内核，不要卸载。

选择标签后：

```bash
git checkout <选择的标签或提交>
git submodule sync --recursive
git submodule update --init --recursive
```

记录版本：

```bash
git rev-parse HEAD
git submodule status
```

---

## 25. 启动 Radxa Dev Container

使用 VS Code 打开：

```bash
code ~/A7Z_LCD_Workspace/linux-a733
```

在 VS Code 中：

```text
Ctrl+Shift+P
→ Dev Containers: Reopen in Container
```

进入容器终端后：

```bash
pwd
git status
make help 2>/dev/null || true
```

先进行一次未修改源码的基线编译：

```bash
make deb
```

### 基线编译的意义

- 验证 Docker 和 Dev Container 正常；
- 验证子模块完整；
- 验证官方源码本身可以编译；
- 确认 Debian 包输出路径和包名；
- 避免后续把环境错误误认为驱动代码错误。

查看结果：

```bash
find .. -maxdepth 3 -type f -name "*.deb" -printf "%p\n" | sort
```

检查 Debian 包：

```bash
for deb in $(find .. -maxdepth 3 -type f -name "*.deb"); do
    echo "===== $deb ====="
    dpkg-deb -f "$deb" Package Version Architecture 2>/dev/null || true
done
```

---

# 第六部分：ST7796S 正式内核驱动

## 26. 推荐驱动框架

推荐新增：

```text
src/drivers/gpu/drm/tiny/st7796s.c
```

并修改：

```text
src/drivers/gpu/drm/tiny/Kconfig
src/drivers/gpu/drm/tiny/Makefile
```

### 不推荐的路线

- 直接复制 Luckfox 为 Raspberry Pi 编译的 `st7796s.ko`；
- 将 Raspberry Pi 的 `Luckfox35CTP.dtbo` 直接放入 A7Z；
- 依赖 `raspi-config`；
- 直接使用 Raspberry Pi 的 GPIO 编号；
- 在不同内核版本之间强行 `insmod --force`；
- 把旧式 fbtft 作为最终长期方案。

### 推荐参考驱动

当前 A733 5.15 源码中已有：

```text
drivers/gpu/drm/tiny/ili9486.c
```

ILI9486 与本项目相似之处：

- SPI；
- 320×480；
- MIPI-DBI；
- reset GPIO；
- DC GPIO；
- backlight；
- DRM framebuffer。

因此可在 `ili9486.c` 基础上创建 `st7796s.c`，但必须替换：

- compatible；
- 初始化命令；
- MADCTL；
- pixel format；
- display mode；
- rotation；
- gamma/power 参数；
- SPI 数据写法中与控制器相关的部分。

---

## 27. 驱动代码的功能模块

`st7796s.c` 至少应包含：

```text
1. of_device_id 匹配表
2. spi_driver
3. probe
4. remove
5. drm_simple_display_pipe_funcs
6. mipi_dbi 初始化
7. reset GPIO
8. DC GPIO
9. backlight
10. 320×480 display mode
11. ST7796S power-on 初始化序列
12. rotation / MADCTL 处理
13. RGB565 格式
14. DRM device 注册
15. 电源管理
```

建议 compatible：

```dts
compatible = "luckfox,3.5-rpi-lcd-ctp";
```

原因：

- 同为 ST7796S 的不同屏幕模组，初始化参数可能不同。
- 使用模组级 compatible 比笼统使用 `"sitronix,st7796s"` 更安全。
- 后续可在驱动 match data 中增加其他 ST7796S 面板变体。

---

## 28. Kconfig 修改建议

在：

```text
src/drivers/gpu/drm/tiny/Kconfig
```

增加类似：

```text
config TINYDRM_ST7796S
    tristate "DRM support for Luckfox ST7796S SPI display"
    depends on DRM && SPI
    select DRM_KMS_HELPER
    select DRM_KMS_CMA_HELPER
    select DRM_MIPI_DBI
    select BACKLIGHT_CLASS_DEVICE
    help
      DRM driver for the Luckfox 3.5-inch 320x480 ST7796S
      SPI display module.
```

实际依赖项应与当前内核中的 `ili9486` 条目保持一致。

---

## 29. Makefile 修改建议

在：

```text
src/drivers/gpu/drm/tiny/Makefile
```

增加：

```make
obj-$(CONFIG_TINYDRM_ST7796S) += st7796s.o
```

---

## 30. 启用内核配置

Radxa 文档推荐修改：

```text
debian/patches/linux/0001-feat-Radxa-common-kernel-config.patch
```

添加或确认：

```text
CONFIG_DRM=y
CONFIG_DRM_MIPI_DBI=m
CONFIG_TINYDRM_ST7796S=m
CONFIG_BACKLIGHT_CLASS_DEVICE=y
CONFIG_BACKLIGHT_PWM=m
CONFIG_TOUCHSCREEN_GOODIX=m
CONFIG_SPI_SPIDEV=m
```

实际使用 `y` 或 `m` 时注意：

- Goodix 可以是模块或内建。
- ST7796S 建议先编译成模块，便于调试。
- 正式稳定后可继续保留模块形式。
- `SPI_SPIDEV` 只在用户态验证阶段需要；正式显示驱动绑定后，显示 SPI 节点不应再绑定 spidev。

---

## 31. ST7796S 驱动调试日志

在 `probe` 和初始化关键步骤增加：

```c
dev_info(dev, "Luckfox ST7796S probe start\n");
dev_info(dev, "SPI speed: %u Hz\n", spi->max_speed_hz);
dev_info(dev, "display mode: 320x480\n");
dev_info(dev, "Luckfox ST7796S initialized\n");
```

错误路径使用：

```c
dev_err(dev, "failed to ...: %d\n", ret);
```

不要在刷新热路径中持续打印日志，否则会明显降低性能。

---

# 第七部分：正式设备树 Overlay

## 32. 正式 Overlay 结构

以下只表示逻辑结构，节点标签和 GPIO 写法必须根据 A7Z 的运行 DTS 修改：

```dts
/dts-v1/;
/plugin/;

/ {
    compatible = "radxa,cubie-a7z";

    /*
     * fragment 1:
     * 启用 SPI1 和对应 pinctrl
     */

    /*
     * fragment 2:
     * 在 SPI1 下添加 ST7796S
     */

    /*
     * fragment 3:
     * 启用 PJ22/PJ23 对应 TWI
     */

    /*
     * fragment 4:
     * 在 TWI 下添加 GT911
     */

    /*
     * fragment 5:
     * 添加 pwm-backlight
     */
};
```

显示节点逻辑模板：

```dts
display@0 {
    compatible = "luckfox,3.5-rpi-lcd-ctp";
    reg = <0>;

    spi-max-frequency = <12000000>;

    dc-gpios = <&gpio_controller PL 7 GPIO_ACTIVE_HIGH>;
    reset-gpios = <&gpio_controller PL 6 GPIO_ACTIVE_LOW>;

    backlight = <&lcd_backlight>;

    rotation = <90>;

    status = "okay";
};
```

首次从：

```text
12 MHz
```

开始。确认稳定后依次测试：

```text
24 MHz
32 MHz
48 MHz
```

触摸节点逻辑模板：

```dts
touchscreen@5d {
    compatible = "goodix,gt911";
    reg = <0x5d>;

    interrupt-parent = <&gpio_controller>;
    interrupts = <GT911_INTERRUPT_SPEC>;

    irq-gpios = <&gpio_controller PB 0 GPIO_ACTIVE_HIGH>;
    reset-gpios = <&gpio_controller PB 1 GPIO_ACTIVE_HIGH>;

    touchscreen-size-x = <320>;
    touchscreen-size-y = <480>;

    status = "okay";
};
```

背光逻辑模板：

```dts
lcd_backlight: backlight {
    compatible = "pwm-backlight";

    pwms = <&pwm_controller PWM_CHANNEL PERIOD_NS PWM_POLARITY>;

    brightness-levels = <
        0 16 32 48 64 80 96 112
        128 144 160 176 192 208 224 255
    >;

    default-brightness-level = <12>;
};
```

模板中的以下内容必须替换：

```text
gpio_controller
PB / PL 表达方式
GT911_INTERRUPT_SPEC
pwm_controller
PWM_CHANNEL
PERIOD_NS
PWM_POLARITY
SPI/TWI 节点 label
pinctrl group
```

---

## 33. Overlay 编译

```bash
dtc \
    -@ \
    -I dts \
    -O dtb \
    -o a7z-luckfox35.dtbo \
    a7z-luckfox35.dts
```

反编译检查：

```bash
dtc \
    -I dtb \
    -O dts \
    -o a7z-luckfox35.check.dts \
    a7z-luckfox35.dtbo
```

安装：

```bash
sudo rsetup
```

选择第三方 Overlay 安装功能。

安装前确保：

- 新 ST7796S 驱动模块已经存在；
- `depmod` 已执行；
- Overlay compatible 与驱动 match table 完全一致；
- 不再使用同一 SPI CS 的 spidev 节点；
- SPI1 只有一个 `reg = <0>` 设备。

---

# 第八部分：重新编译内核 Debian 包

## 34. 修改版本号

建议在 Debian 包版本中加入本地标记，例如：

```text
a7z-st7796s1
```

具体修改位置以仓库 `debian/changelog` 为准。

修改后记录：

```bash
git diff --stat
git diff > ../patch/st7796s-a7z.patch
```

---

## 35. 编译

在 Dev Container 中：

```bash
cd ~/A7Z_LCD_Workspace/linux-a733
make deb
```

首次完整编译后，可参考 Radxa 文档使用增量构建，但正式发布前应再次执行干净构建。

保存日志：

```bash
make deb 2>&1 | tee ../output-debs/build-st7796s.log
```

检查生成包：

```bash
find .. -maxdepth 3 -type f -name "*.deb" -printf "%p\n" | sort
```

列出包信息：

```bash
for deb in $(find .. -maxdepth 3 -type f -name "*.deb"); do
    dpkg-deb -f "$deb" Package Version Architecture
done
```

---

# 第九部分：传输与安装

## 36. 将 Debian 包传到板卡

PC 端：

```bash
scp \
    /path/to/generated/*.deb \
    <A7Z用户名>@<A7Z_IP>:/home/<A7Z用户名>/a7z-lcd-port/04_packages/
```

将 Overlay 传过去：

```bash
scp \
    a7z-luckfox35.dts \
    a7z-luckfox35.dtbo \
    <A7Z用户名>@<A7Z_IP>:/home/<A7Z用户名>/a7z-lcd-port/02_overlay/
```

---

## 37. 安装前检查

板端：

```bash
cd ~/a7z-lcd-port/04_packages

for deb in *.deb; do
    echo "===== $deb ====="
    dpkg-deb -f "$deb" Package Version Architecture
done
```

确认包架构为：

```text
arm64
```

再次备份：

```bash
sudo tar \
    --one-file-system \
    -C / \
    -czf "$HOME/a7z-lcd-port/backup/boot-before-new-kernel-$(date +%Y%m%d-%H%M%S).tar.gz" \
    boot
```

---

## 38. 安装原则

不要使用：

```bash
sudo dpkg -i *.deb
```

盲目安装所有包。

应先根据包名选出：

- kernel image；
- kernel modules；
- DTB；
- headers；
- 必要的 firmware 或配套包。

优先使用：

```bash
sudo apt install ./<包1>.deb ./<包2>.deb ./<包3>.deb
```

安装后：

```bash
sudo depmod -a
sudo update-initramfs -u -k all 2>/dev/null || true
```

检查启动配置是否保留旧内核。

确认后再重启：

```bash
sudo reboot
```

---

# 第十部分：启动后验证

## 39. 验证内核版本

```bash
uname -a
uname -r
```

确认是刚编译的版本。

---

## 40. 验证模块

```bash
modinfo st7796s 2>/dev/null || true
modinfo goodix 2>/dev/null || true
```

手动加载显示模块：

```bash
sudo modprobe st7796s
```

检查：

```bash
lsmod | grep -Ei 'st7796|goodix|mipi_dbi'
```

---

## 41. 验证设备树是否生效

```bash
sudo dtc \
    -I fs \
    -O dts \
    -o ~/a7z-lcd-port/05_logs/running-after-lcd.dts \
    /sys/firmware/devicetree/base
```

查找：

```bash
grep -nEi -C 8 \
    'luckfox|st7796|goodix|gt911|pwm-backlight' \
    ~/a7z-lcd-port/05_logs/running-after-lcd.dts
```

---

## 42. 验证显示设备

```bash
ls -l /dev/dri
ls -l /sys/class/drm
ls -l /sys/class/backlight
```

检查日志：

```bash
dmesg -T | grep -Ei \
    'st7796|mipi.dbi|drm|spi|panel|backlight' \
    | tee ~/a7z-lcd-port/05_logs/st7796s-drm.log
```

可能出现：

```text
/dev/dri/card0
/dev/dri/card1
```

SPI 屏幕不一定是 `card0`，应通过：

```bash
for card in /sys/class/drm/card*; do
    echo "===== $card ====="
    readlink -f "$card/device"
done
```

确认对应设备。

---

## 43. 验证 framebuffer

部分 DRM 驱动启用 fbdev emulation 后会出现：

```bash
ls -l /dev/fb*
```

查看：

```bash
cat /sys/class/graphics/fb*/name 2>/dev/null
```

测试填充 framebuffer 前，应确认像素格式、分辨率和目标 framebuffer，不要随意向现有主显示 framebuffer 写数据。

---

## 44. 验证触摸

```bash
dmesg -T | grep -Ei 'goodix|gt911|input'
cat /proc/bus/input/devices
sudo evtest
```

确认触摸中断计数增长：

```bash
watch -n 1 "grep -Ei 'goodix|gt911|gpio' /proc/interrupts"
```

---

# 第十一部分：桌面显示与触摸映射

## 45. 先确认系统使用 X11 还是 Wayland

```bash
echo "$XDG_SESSION_TYPE"
loginctl list-sessions
```

通过 SSH 登录时环境变量可能为空，应在本地图形会话中检查。

---

## 46. X11 触摸映射

安装：

```bash
sudo apt install -y xinput
```

查看设备：

```bash
DISPLAY=:0 xinput list
```

查看 Goodix 属性：

```bash
DISPLAY=:0 xinput list-props "<Goodix设备名称>"
```

旋转可以通过 Coordinate Transformation Matrix 实现，但具体矩阵取决于：

- 屏幕旋转角度；
- X/Y 是否交换；
- X/Y 是否反向。

优先在设备树中完成基础方向校正，X11 只做最终映射。

---

## 47. Wayland 触摸映射

Wayland 下优先依赖：

- DRM connector 的 rotation；
- libinput；
- compositor 输出映射；
- 设备树 touchscreen 属性。

不要照搬 Raspberry Pi 的 `wlr-randr --output SPI-1` 名称，A7Z 实际输出名称应通过 compositor 工具查询。

---

## 48. GUI 输出策略

可选方案：

### 方案 A：SPI 屏作为独立 DRM 显示设备

适用于：

- Qt DRM/KMS；
- LVGL DRM；
- Weston；
- kiosk 应用；
- 自定义全屏应用。

这是推荐方案。

### 方案 B：将 HDMI 桌面复制到 SPI 屏

适用于快速演示，但存在：

- CPU 占用较高；
- SPI 带宽有限；
- 画面延迟；
- 帧率较低。

不要直接使用仅适用于 Raspberry Pi GPU 的 `fbcp` 实现。

### 方案 C：应用直接渲染到 SPI DRM 设备

最适合最终产品：

- 控件少；
- 分辨率固定；
- GUI 更新区域可控；
- 不依赖完整桌面环境。

---

# 第十二部分：背光 PWM

## 49. 背光调试顺序

### 第一步：GPIO 常亮

首次点屏时，PB5 先配置为 GPIO 高电平，只验证背光和显示。

### 第二步：PWM

屏幕稳定后再切换为 PWM：

- 找到 PB5 对应 PWM0-1 的 pinctrl；
- 建立 `pwm-backlight` 节点；
- 设置合理周期；
- 配置 brightness levels。

检查：

```bash
ls -l /sys/class/backlight
```

假设出现：

```text
/sys/class/backlight/lcd-backlight
```

则：

```bash
cat /sys/class/backlight/lcd-backlight/max_brightness
cat /sys/class/backlight/lcd-backlight/brightness
```

调节：

```bash
echo 128 | sudo tee \
    /sys/class/backlight/lcd-backlight/brightness
```

具体范围以 `max_brightness` 为准。

---

# 第十三部分：性能预期

## 50. SPI 带宽

320×480、RGB565 一帧数据量：

```text
320 × 480 × 2 = 307200 Byte
```

理论全屏帧率：

| SPI 时钟 | 理论上限，不含协议开销 |
|---:|---:|
| 12MHz | 约 4.9 fps |
| 24MHz | 约 9.8 fps |
| 32MHz | 约 13.0 fps |
| 48MHz | 约 19.5 fps |

实际帧率会更低。

因此：

- 适合状态界面、仪表盘、菜单、控制面板；
- 不适合高帧率视频；
- GUI 应尽量减少全屏刷新；
- 驱动和应用应优先使用局部 damage 更新；
- 先保证 24MHz 稳定，再尝试更高频率。

---

# 第十四部分：故障排查

## 51. `/dev/spidev*` 不存在

检查：

```bash
grep CONFIG_SPI_SPIDEV \
    ~/a7z-lcd-port/00_baseline/kernel-config.txt

dmesg -T | grep -Ei 'spi|spidev|pinctrl'
```

可能原因：

- SPI1 未启用；
- pinctrl 不正确；
- spidev 模块未加载；
- 设备树中没有 spidev 子节点；
- SPI1 被其他设备占用。

---

## 52. GT911 扫描不到

检查：

```bash
i2cdetect -l
sudo gpioinfo
dmesg -T | grep -Ei 'i2c|twi|goodix|gpio|pinctrl'
```

重点排查：

- PJ22/PJ23 是否选择同一 TWI 控制器；
- TP_RST 是否为高；
- TP_INT 上电时序；
- I²C 地址 0x5d/0x14；
- 3.3V 逻辑；
- 屏幕方向；
- 排针接触；
- I²C 上拉。

---

## 53. 屏幕背光亮但无图像

说明：

- 5V 供电可能正常；
- 背光正常；
- 不代表 ST7796S 已初始化。

检查：

- SPI CLK；
- MOSI；
- CS；
- DC；
- RESET；
- 初始化延时；
- Sleep Out；
- Display On；
- RGB565；
- 地址窗口。

最好使用逻辑分析仪观察：

```text
CS
CLK
MOSI
DC
RESET
```

---

## 54. 屏幕颜色错误

可能原因：

- RGB/BGR 设置；
- RGB565 大小端；
- MADCTL；
- 像素格式命令；
- Python 字节序；
- DRM format 与控制器写入格式不一致。

---

## 55. 图像方向不正确

依次排查：

1. ST7796S MADCTL。
2. 驱动 rotation 属性。
3. DRM connector orientation。
4. GUI compositor 旋转。
5. GT911 的 swapped/inverted 属性。

不要同时在四个层级叠加旋转。

---

## 56. `modprobe st7796s` 报 Invalid module format

执行：

```bash
uname -r
modinfo st7796s | grep -E 'vermagic|filename'
dmesg -T | tail -100
```

原因通常是：

- 模块不是为当前内核编译；
- vermagic 不一致；
- `CONFIG_MODVERSIONS` 不一致；
- 编译器/配置不一致；
- 只复制了 `.ko`，没有安装匹配内核。

正确处理方式是安装同一次 `make deb` 生成的完整内核和模块包。

---

## 57. Overlay 安装后无法启动

回退原则：

1. 不删除旧内核。
2. 保留串口或 HDMI 调试条件。
3. 在启动菜单选择旧内核。
4. 移除有问题的 Overlay。
5. 恢复 `/boot` 备份。
6. 不要一次同时修改内核、DTB、Overlay、桌面和触摸配置。

每次只做一个可验证改动。

---

# 第十五部分：验收标准

## 58. 阶段验收表

| 阶段 | 验收标准 |
|---|---|
| 0 | 系统、内核、设备树和 `/boot` 已备份 |
| 1 | 明确 SPI1、TWI、GPIO、PWM 的真实节点和 pinctrl |
| 2 | `/dev/spidevX.0` 和目标 `/dev/i2c-X` 可用 |
| 3 | GT911 被 Goodix 驱动识别，`evtest` 有事件 |
| 4 | 用户态程序能稳定显示红绿蓝及图片 |
| 5 | PC 上 `make deb` 成功生成内核包 |
| 6 | ST7796S TinyDRM 驱动成功 probe |
| 7 | `/dev/dri/cardX` 或对应 framebuffer 出现 |
| 8 | GUI 可显示，触摸方向正确 |
| 9 | PWM 背光可调 |
| 10 | 连续重启和运行稳定，无明显错误日志 |

---

# 第十六部分：当前最先执行的任务

## 59. 现在先执行，不要立即编译驱动

在 A7Z 板端依次执行：

```bash
mkdir -p ~/a7z-lcd-port/{00_baseline,01_dts,02_overlay,03_userspace,04_packages,05_logs,backup}
```

然后完成：

```text
第 5 节：安装工具
第 6 节：采集系统信息
第 7 节：导出运行设备树
第 8 节：备份 /boot
```

最关键的输出文件：

```text
00_baseline/uname-a.txt
00_baseline/kernel-config-lcd-related.txt
00_baseline/device-nodes.txt
00_baseline/boot-files.txt
01_dts/running-a7z.dts
01_dts/spi1-analysis.txt
01_dts/i2c-analysis.txt
01_dts/gpio-analysis.txt
```

这些文件用于确定下一步可直接编译的：

```text
a7z-lcd-bus-overlay.dts
a7z-luckfox35-overlay.dts
st7796s.c
Kconfig patch
Makefile patch
```

---

# 参考资料

1. [Radxa Cubie A7Z 硬件使用](https://docs.radxa.com/cubie/a7z/hardware-use)
2. [Radxa Cubie A7Z 40 Pin GPIO 接口](https://docs.radxa.com/cubie/a7z/hardware-use/pin-gpio)
3. [Radxa Cubie A7Z Kernel 开发](https://docs.radxa.com/cubie/a7z/low-level-dev/build-system/kernel)
4. [Radxa linux-a733 内核打包仓库](https://github.com/radxa-pkg/linux-a733)
5. [Luckfox 3.5-RPi-LCD-CTP](https://wiki.luckfox.com/zh/Display/3.5inch-RPi-LCD-CTP/)
6. [A733 5.15 Goodix 驱动源码](https://github.com/radxa/kernel/blob/e41499895c17074874f4c48ff04041c57d8dfd99/drivers/input/touchscreen/goodix.c)
7. [A733 5.15 TinyDRM Kconfig](https://github.com/radxa/kernel/blob/e41499895c17074874f4c48ff04041c57d8dfd99/drivers/gpu/drm/tiny/Kconfig)

---

## 版本说明

本文档是第一版实施路线，重点是建立安全、可回退的驱动移植流程。

当前不直接给出最终可编译 Overlay 和 `st7796s.c`，原因是这些文件必须依赖实际板端信息，包括：

- 当前系统内核版本；
- 实际启动 DTB；
- SPI1 节点 label；
- PJ22/PJ23 对应的可用 TWI 节点；
- A733 GPIO binding；
- PWM 控制器和通道；
- Radxa 当前 Overlay 加载方式。

在取得第 59 节列出的板端文件后，才适合生成精确代码，避免凭空猜测设备树节点导致无法启动。
