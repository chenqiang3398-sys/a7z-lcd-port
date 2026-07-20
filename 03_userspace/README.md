# Cubie A7Z ST7796S 用户态点屏程序

本目录用于在编写内核 DRM 驱动前，独立验证：

- SPI1；
- ST7796S 初始化序列；
- PL6 RESET；
- PL7 DC；
- PB5 背光；
- RGB565 字节序；
- RGB/BGR；
- 320×480 地址窗口；
- SPI 频率稳定性。

GT911 已由内核 Goodix 驱动管理，本程序不会访问触摸 I²C。

## 1. 官方参考

初始化序列来自：

```text
vebdor-demo/3inch5-RPi-LCD-CTP-RPI-Demo/st7796.py
vebdor-demo/St7796s/st7796s.bin
```

两者的 Power、VCOM、Gamma、MADCTL 和 RGB565 参数一致。

官方 Demo 中存在几个不能直接移植的部分：

- 使用 Raspberry Pi `gpiozero`/BCM GPIO；
- 固定 `/dev/spidev0.0`；
- 一开始使用 40 MHz；
- 部分窗口调用把终点写成 `width`/`height`，可能越过合法端点；
- 图像窗口函数存在固定宽度 `240` 等不适用于当前验证的代码。

本目录代码已针对 Cubie A7Z 重写。

## 2. 已确认的 Cubie A7Z GPIO

| 信号 | SoC 引脚 | Linux GPIO | 物理 Pin |
|---|---|---|---:|
| LCD_PWM | PB5 | `/dev/gpiochip0` line 37 | 12 |
| LCD_RESET | PL6 | `/dev/gpiochip1` line 6 | 13 |
| LCD_DC | PL7 | `/dev/gpiochip1` line 7 | 15 |

不要使用 gpiochip0 line 41/42。它们是物理 Pin 8/10，不是 LCD_RESET/DC。

## 3. 板端前置检查

确认 SPI1 spidev：

```bash
ls -l /dev/spidev*

grep -n 'fdtoverlays' /boot/extlinux/extlinux.conf
```

当前应启用：

```text
sun60iw2p1-spi1-spidev.dtbo
sun60iw2p1-twi7.dtbo
sun60iw2p1-luckfox-gt911-fixed-v2.dtbo
```

旧 ST7796S/fbtft Overlay 必须停用，否则会与 spidev 争用 SPI1 CS0。

确认三个 GPIO：

```bash
sudo gpioinfo | grep -Ei -C 2 'PIN_12|PIN_13|PIN_15'
```

如果背光仍被之前的 `gpioset` 占用：

```bash
ps -ef | grep '[g]pioset'
```

在原终端按 `Ctrl+C` 释放。Python 程序申请 GPIO 时若出现 `Device or resource busy`，不要强杀未知进程，先用 `gpioinfo` 查明 consumer。

## 4. 安装依赖

```bash
sudo apt update
sudo apt install -y python3-spidev python3-pil python3-pip
sudo apt install -y python3-periphery
```

部分 A733 Debian 软件源没有 `python3-spidev` 或
`python3-periphery`。这种情况下，由于测试程序使用 `sudo python3`
访问 SPI/GPIO，模块也必须安装到 root 使用的 Python 环境：

```bash
sudo -H python3 -m pip install spidev python-periphery
```

分别验证普通用户和 sudo 环境。真正运行测试时，以下第二组必须成功：

```bash
python3 -c "import spidev; print('spidev OK')"
python3 -c "from periphery import GPIO; print('periphery OK')"
python3 -c "from PIL import Image; print('Pillow OK')"

sudo python3 -c "import spidev; print('sudo spidev OK')"
sudo python3 -c "from periphery import GPIO; print('sudo periphery OK')"
sudo python3 -c "from PIL import Image; print('sudo Pillow OK')"
```

如果出现：

```text
Requirement already satisfied: spidev in /home/radxa/.local/...
```

只说明普通用户 `radxa` 能导入，不代表 `sudo python3` 能导入。`sudo`
通常不会读取 `/home/radxa/.local/lib/python3.9/site-packages`。

## 5. 传输到板卡

使用 Xftp 将以下文件上传到：

```text
/home/radxa/a7z-lcd-port/03_userspace/
```

文件：

```text
st7796s.py
test_solid_color.py
test_color_bars.py
test_quadrants.py
test_image.py
README.md
```

## 6. 确定 SPI 设备

```bash
ls -l /dev/spidev*
```

默认程序使用：

```text
/dev/spidev1.0
```

如果实际编号不同，通过 `--spi` 指定：

```bash
sudo python3 test_solid_color.py --spi /dev/spidevX.0
```

## 7. 首次点屏

首次只使用 4 MHz：

```bash
cd ~/a7z-lcd-port/03_userspace

sudo python3 test_solid_color.py \
    --spi /dev/spidev1.0 \
    --speed 4000000 \
    --hold 3
```

预期依次显示：

```text
红 → 绿 → 蓝 → 白 → 黑
```

如果报背光 GPIO busy，但背光已由外部 `gpioset` 拉高，可临时执行：

```bash
sudo python3 test_solid_color.py \
    --spi /dev/spidev1.0 \
    --speed 4000000 \
    --no-backlight-control
```

更推荐先释放旧 `gpioset`，让程序统一管理 GPIO。

## 8. 图案测试

色条：

```bash
sudo python3 test_color_bars.py \
    --spi /dev/spidev1.0 \
    --speed 4000000
```

四象限：

```bash
sudo python3 test_quadrants.py \
    --spi /dev/spidev1.0 \
    --speed 4000000
```

预期：

```text
左上红    右上绿
左下蓝    右下白
```

如果位置不对，记录实际位置，不要同时修改 MADCTL、宽高和应用图像。

## 9. 图片测试

```bash
sudo python3 test_image.py \
    --spi /dev/spidev1.0 \
    --speed 4000000 \
    --fit contain \
    /path/to/test.png
```

`--fit`：

- `contain`：保持比例，黑边补齐；
- `cover`：保持比例，裁剪填满；
- `stretch`：直接拉伸到 320×480。

代码使用 `thumbnail/resize/crop` 实现这些模式，兼容 Debian 11 自带的旧版
Pillow，不依赖较新版本才提供的 `ImageOps.contain()`。

## 10. 提高 SPI 频率

只有 4 MHz 完全稳定后，依次测试：

```bash
sudo python3 test_solid_color.py --speed 8000000
sudo python3 test_solid_color.py --speed 12000000
sudo python3 test_solid_color.py --speed 24000000
```

不要跳过中间频率直接使用官方 Demo 的 40 MHz。

每个频率记录：

- 是否花屏；
- 是否错行；
- 是否出现随机像素；
- 颜色是否错误；
- 初始化是否偶发失败；
- 连续刷新是否稳定。

## 11. 常见故障

### `/dev/spidev*` 不存在

SPI1 spidev Overlay 没有进入实际 `fdtoverlays`，或者旧 LCD Overlay仍占用 CS0。

### `Device or resource busy`

GPIO 被 `gpioset`、旧显示驱动或其他进程占用。使用 `gpioinfo` 检查 consumer。

### 背光亮但无图像

背光独立于 ST7796S。检查 RESET、DC、CS、CLK、MOSI 和初始化序列。

### 红蓝颠倒

记录实际表现，随后只调整 MADCTL 的 RGB/BGR 位，不要同时交换 RGB565 字节。

### 颜色完全异常

检查 RGB565 高字节在前，以及像素格式命令：

```text
0x3A, 0x05
```

### 画面偏移或越界

当前合法窗口为：

```text
X: 0～319
Y: 0～479
```

本代码已修正官方 Demo 中部分调用使用 `320`/`480` 作为终点的问题。

## 12. 安全退出

测试脚本完成后会关闭 SPI 和 GPIO，并在释放 line 37 前主动把背光写成
0。若使用 `Ctrl+C`，Python 上下文管理器也会执行相同清理。

GPIO 控制器可能在 line handle 关闭后继续锁存最后一个输出值，因此仅
调用 `close()` 不保证电平自动恢复为 0。旧版本测试结束后背光一直亮，
就是因为释放前没有显式写 0。

如果希望程序退出后继续保持背光，可以添加：

```text
--keep-backlight-on
```

不要在程序运行时同时用 `gpioset` 控制同一 GPIO。
