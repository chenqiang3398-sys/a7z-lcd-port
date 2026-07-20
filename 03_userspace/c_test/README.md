# ST7796S 用户态 C 测试

该程序把已经由 Python 验证成功的 Luckfox ST7796S 初始化序列迁移到 C，
用于测量：

- spidev 全屏传输时间；
- 实际帧率；
- SPI 有效吞吐量；
- 不同 SPI 频率的稳定性；
- Python 和 C 用户态方案的性能差异。

它不是最终内核驱动，也不会注册 DRM 设备。

## 1. GPIO 和 SPI

默认参数：

```text
SPI       /dev/spidev1.0
RESET     /dev/gpiochip1 line 6  (PL6, Pin 13)
DC        /dev/gpiochip1 line 7  (PL7, Pin 15)
BACKLIGHT /dev/gpiochip0 line 37 (PB5, Pin 12)
SPI mode  0
SPI clock 4 MHz
```

程序直接使用 Linux GPIO character-device v1 ioctl，不依赖 libgpiod，
适合当前 Debian 11/A733 5.15 环境。

## 2. 上传和编译

使用 Xftp 上传整个 `c_test` 目录到：

```text
/home/radxa/a7z-lcd-port/03_userspace/c_test/
```

板端执行：

```bash
cd ~/a7z-lcd-port/03_userspace/c_test

sudo apt install -y build-essential
make
```

成功后生成：

```text
st7796s_test
```

## 3. 首次四象限验证

确保没有旧 `gpioset` 占用 line 37：

```bash
pgrep -af gpioset
sudo gpioinfo | grep -Ei -C 2 'PIN_12|PIN_13|PIN_15'
```

运行：

```bash
sudo ./st7796s_test \
    --mode quadrants \
    --spi /dev/spidev1.0 \
    --speed 4000000 \
    --hold 10
```

预期：

```text
左上红    右上绿
左下蓝    右下白
```

## 4. 其他图案

纯色：

```bash
sudo ./st7796s_test \
    --mode solid \
    --speed 4000000 \
    --loops 2 \
    --hold 2
```

八色条：

```bash
sudo ./st7796s_test \
    --mode bars \
    --speed 4000000 \
    --hold 10
```

## 5. 性能测试

4 MHz：

```bash
sudo ./st7796s_test \
    --mode benchmark \
    --speed 4000000 \
    --loops 20 \
    --hold 2
```

然后依次测试：

```bash
sudo ./st7796s_test --mode benchmark --speed 8000000  --loops 50
sudo ./st7796s_test --mode benchmark --speed 12000000 --loops 50
sudo ./st7796s_test --mode benchmark --speed 24000000 --loops 100
sudo ./st7796s_test --mode benchmark --speed 32000000 --loops 100
sudo ./st7796s_test --mode benchmark --speed 40000000 --loops 100
```

程序输出：

```text
Frames
Elapsed
Average ms/frame
Measured fps
Measured MiB/s
```

每一级还要观察：

- 花屏；
- 错行；
- 随机像素；
- 初始化失败；
- SPI transfer error；
- 系统稳定性。

## 6. 背光

默认在退出前主动关闭背光。

退出后保持背光：

```text
--keep-backlight-on
```

如果背光由其他进程控制：

```text
--no-backlight-control
```

但不能让另一个进程以 `37=0` 关闭背光。

## 7. 验收记录

建议记录：

| SPI Hz | 平均 ms/帧 | fps | MiB/s | 是否稳定 |
|---:|---:|---:|---:|---|
| 4,000,000 | | | | |
| 8,000,000 | | | | |
| 12,000,000 | | | | |
| 24,000,000 | | | | |
| 32,000,000 | | | | |
| 40,000,000 | | | | |

确定最高稳定频率后，再开始 TinyDRM 内核驱动。

