# Cubie A7Z 屏幕驱动移植 Bug 汇总与解决记录

> 用途：集中记录移植过程中遇到的故障、现象、根因、解决方法和防止复发措施。  
> 原则：每个 Bug 必须记录“现象—证据—根因—修复—验证”，不能只记录最终命令。

---

## Bug 001：GT911 未连接时，I²C 总线扫描不到设备

### 现象

执行：

```bash
sudo i2cdetect -y 7
```

总线地址全部显示：

```text
--
```

`/proc/bus/input/devices` 中没有 Goodix 输入设备。

### 根因

首次测试时屏幕模块没有正确连接或没有上电。TWI7 控制器本身存在，但总线上没有 GT911 应答。

### 处理

确认屏幕方向、5V、GND、PJ22/SCL 和 PJ23/SDA，保持屏幕连接后重新扫描。

### 结果

出现：

```text
0x5d
```

说明 GT911 硬件、供电和 I²C 通信基本正常。

### 经验

I²C 控制器存在与 I²C 外设存在是两个不同状态：

```text
/dev/i2c-7 存在
```

只证明控制器和字符设备可用，不证明 GT911 已连接。

---

## Bug 002：普通用户无法读取 `dmesg`

### 现象

```text
dmesg: read kernel buffer failed: Operation not permitted
```

### 根因

系统启用了内核日志访问限制，普通用户不能读取内核 ring buffer。

### 解决

使用：

```bash
sudo dmesg -T
```

例如：

```bash
sudo dmesg -T | grep -Ei 'goodix|gt911|7-005d'
```

### 经验

这不是驱动错误，只是权限错误。不要因为看不到日志就判断驱动没有加载。

---

## Bug 003：屏幕后插入后，Goodix 模块已加载但没有重新 probe

### 现象

`lsmod` 显示：

```text
goodix 24576 0
```

屏幕插入后 `i2cdetect` 能看到 `0x5d`，但最初没有 Goodix 输入设备。

再次执行：

```bash
sudo modprobe goodix
```

没有明显变化。

### 根因

`goodix` 模块此前已经加载。对已加载模块再次执行 `modprobe` 不会卸载重载，也不保证重新执行失败过的 probe。

### 解决

最稳妥的方式是保持屏幕连接并重启：

```bash
sudo reboot
```

也可以：

```bash
sudo modprobe -r goodix
sudo modprobe goodix
```

### 结果

日志出现：

```text
Goodix-TS 7-005d: ID 911, version: 1060
input: Goodix Capacitive TouchScreen ...
```

### 经验

调试固定焊接设备时，尽量在上电前连接好硬件。热插拔一个并非为热插拔设计的 I²C/GPIO 模块，可能错过复位、地址选择或首次 probe。

---

## Bug 004：Goodix 输入设备已注册，但触摸完全没有事件

### 现象

系统出现：

```text
/dev/input/event6
Name="Goodix Capacitive TouchScreen"
```

`evtest` 能列出设备和坐标能力：

```text
ABS_X: 0～319
ABS_Y: 0～479
ABS_MT_SLOT: 0～4
```

但是进入：

```text
Testing ... (interrupt to exit)
```

触摸、滑动屏幕没有任何输出。

内核日志：

```text
Goodix-TS 7-005d: request IRQ failed: -22
```

### 错误码含义

```text
-22 = -EINVAL
```

表示传入的中断参数无效。

### 根因

原 GT911 Overlay 只有：

```dts
irq-gpios = <&pio 1 0 GPIO_ACTIVE_LOW>;
reset-gpios = <&pio 1 1 GPIO_ACTIVE_LOW>;
```

缺少标准硬件中断描述：

```dts
interrupt-parent
interrupts
```

因此驱动虽然能通过 I²C：

- 复位芯片；
- 读取 GT911 ID；
- 注册 Linux input 设备；

但无法申请 PB0 IRQ。没有中断，驱动不知道何时读取触摸坐标。

### 修复

在 `gt911@5d` 中增加：

```dts
interrupt-parent = <&pio>;
interrupts = <1 0 2>;
```

含义：

```text
1 = GPIO bank B
0 = PB0
2 = IRQ_TYPE_EDGE_FALLING
```

最终节点：

```dts
gt911@5d {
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
```

### 验证

修复后：

- 不再出现 `request IRQ failed: -22`；
- `/proc/interrupts` 中出现对应 GPIO/Goodix 中断；
- `evtest` 触摸时出现坐标、按下、移动、抬起事件。

### 最终状态

已成功解决。

---

## Bug 005：误以为 `evtest` 卡死

### 现象

选择 Goodix 后停留在：

```text
Testing ... (interrupt to exit)
```

输入 `y` 没有反应。

### 根因

`evtest` 是事件监听工具。进入 Testing 后会一直等待输入事件，本来就不会自动结束，也不接受 `y` 作为确认。

### 正确操作

- 用手指触摸屏幕；
- 观察事件输出；
- 使用 `Ctrl+C` 退出。

如果触摸没有输出，应检查 IRQ，而不是继续在终端输入字符。

---

## Bug 006：屏幕没有画面，但误认为 GT911 调试失败

### 现象

GT911 已在 I²C 上被识别，但 LCD 没有亮出画面。

### 根因

GT911 和 ST7796S 是两个独立控制器：

```text
GT911：I²C 触摸
ST7796S：SPI 显示
```

触摸成功不代表显示成功。当前 ST7796S 还没有用户态初始化程序或正式内核驱动向其发送命令和像素数据。

### 处理

将触摸和显示分阶段验证：

1. 先完成 GT911 I²C、IRQ 和 input；
2. 再切换 SPI1 到 spidev；
3. 编写用户态 ST7796S 点屏程序；
4. 最后编写 TinyDRM 驱动。

### 经验

背光亮、触摸工作、LCD 出图是三个不同验收项。

---

## Bug 007：背光 GPIO 显示 `[used]`

### 现象

```text
line 37: "PIN_12" "gpioset" output active-high [used]
```

担心 `[used]` 表示错误。

### 根因

该 GPIO 正被运行中的 `gpioset` 进程占用，因此显示 consumer 为 `gpioset`，状态为 `[used]`。

### 结论

这是正常现象，说明：

- line 37 已申请；
- 配置为输出；
- GPIO 使用 active-high 逻辑定义。

`active-high` 不是当前电平读数。必须结合实际 `gpioset` 命令判断。例如：

```text
/usr/bin/gpioset ... gpiochip0 37=0
```

表示 line 37 当前被要求输出逻辑 0，背光会保持关闭。

使用：

```bash
sudo gpioset -m wait gpiochip0 37=1
```

时需要保持命令运行，使用 `Ctrl+C` 释放。

---

## Bug 008：SPI 显示 Overlay 与 spidev 同时启用

### 现象

rsetup 中同时出现：

```text
[*] Luckfox 3.5 LCD ... on SPI1
[*] Enable spidev on SPI1
```

运行设备树中显示节点占用：

```dts
reg = <0>;
```

而 spidev 被禁用或 `/dev/spidev*` 不出现。

### 根因

两个节点同时使用 SPI1 CS0：

```text
SPI1 + CS0
```

同一 SPI chip select 不能同时绑定显示设备和 spidev。

### 解决

用户态点屏阶段：

```text
旧 LCD/ST7796S Overlay：停用
SPI1 spidev Overlay：启用
```

正式内核显示驱动阶段：

```text
SPI1 spidev Overlay：停用
正式 ST7796S Overlay：启用
```

### 经验

`/dev/spidevX.0` 不存在并不一定是 SPI 控制器坏了，也可能是 CS0 已经被另一个内核设备节点占用。

---

## Bug 009：两个 GT911 Overlay 标题完全相同，rsetup 中无法区分

### 现象

rsetup 显示：

```text
[*] Luckfox 3.5 GT911 touch ...
[ ] Luckfox 3.5 GT911 touch ...
```

无法知道哪一个是旧版、哪一个是 IRQ 修正版。

### 根因

修正版沿用了原 Overlay 的 metadata title。

### 解决

把修正版标题改为：

```text
Luckfox 3.5 GT911 touch FIXED IRQ ...
```

并用新文件名编译：

```text
sun60iw2p1-luckfox-gt911-fixed-v2.dtbo
```

### 经验

第三方 Overlay 的：

- 文件名；
- metadata title；
- description；
- 本地版本号；

都应该包含可区分的版本信息，否则容易勾选错误版本。

---

## Bug 010：修正版 DTBO 已安装并在 rsetup 勾选，但启动后完全没有 `7-005d`

### 现象

文件存在：

```text
/boot/dtbo/sun60iw2p1-luckfox-gt911-fixed-v2.dtbo
```

旧版本也已经变成：

```text
*.dtbo.disabled
```

但重启后：

```bash
ls /sys/bus/i2c/devices/7-005d
```

返回：

```text
No such file or directory
```

`dmesg` 只有：

```text
GTP driver init ...
```

没有：

```text
Goodix-TS 7-005d ...
```

运行设备树中：

- TWI7 为 `status = "okay"`；
- 不存在 `gt911@5d`。

### 关键证据

`/boot/extlinux/extlinux.conf` 中实际只有：

```text
fdtoverlays \
 /boot/dtbo/sun60iw2p1-spi1-spidev.dtbo \
 /boot/dtbo/sun60iw2p1-twi7.dtbo
```

缺少：

```text
/boot/dtbo/sun60iw2p1-luckfox-gt911-fixed-v2.dtbo
```

### 根因

rsetup 完成了第三方 DTBO 的安装/启停文件处理，但没有把该第三方 Overlay 写入本次内核启动项的 `fdtoverlays`。

因此：

```text
文件存在 ≠ U-Boot 加载
```

### 临时验证修复

先备份：

```bash
sudo cp -a /boot/extlinux/extlinux.conf \
    /boot/extlinux/extlinux.conf.before-gt911-fixed
```

将 fixed-v2 添加到 `fdtoverlays`：

```bash
sudo sed -i \
    '/^[[:space:]]*fdtoverlays / s#$# /boot/dtbo/sun60iw2p1-luckfox-gt911-fixed-v2.dtbo#' \
    /boot/extlinux/extlinux.conf
```

确认最终顺序：

```text
spi1-spidev.dtbo
twi7.dtbo
luckfox-gt911-fixed-v2.dtbo
```

保持屏幕连接后重启：

```bash
sudo reboot
```

### 验证

重启后确认：

```bash
ls -la /sys/bus/i2c/devices/7-005d

sudo dmesg -T | grep -Ei \
    'goodix|gt911|7-005d|touchscreen|request IRQ'

sudo evtest
```

最终 GT911 正常识别，中断成功，触摸事件正常。

### 最终状态

已成功解决。

### 遗留风险

`extlinux.conf` 文件头明确说明它由工具自动生成：

```text
Do not edit this file manually, use: u-boot-update
```

以后运行：

```bash
sudo u-boot-update
```

可能覆盖本次手动加入的 fixed-v2。

因此后续需要继续查找 rsetup/u-boot-update 的持久化配置来源，把 fixed-v2 加入生成配置。完成前，每次升级内核或运行 `u-boot-update` 后必须检查：

```bash
grep -n 'fdtoverlays' /boot/extlinux/extlinux.conf
```

---

## Bug 011：`readlink -f .../driver` 不能可靠证明驱动已经绑定

### 现象

执行：

```bash
readlink -f /sys/bus/i2c/devices/7-005d/driver
```

可能打印一个规范化路径，看起来像存在 driver。

### 问题

仅看规范化后的字符串不够可靠，不能代替检查符号链接本身。

### 正确检查

```bash
ls -l /sys/bus/i2c/devices/7-005d/driver
```

绑定成功时会看到指向 I²C driver 目录的符号链接。

还可以检查：

```bash
cat /sys/bus/i2c/devices/7-005d/modalias
cat /sys/bus/i2c/devices/7-005d/uevent
```

---

## Bug 012：Goodix 配置固件和 regulator warning

### 现象

日志：

```text
supply AVDD28 not found, using dummy regulator
supply VDDIO not found, using dummy regulator
Direct firmware load for goodix_911_cfg.bin failed with error -2
```

### 判断

随后驱动仍然能够：

```text
ID 911, version: 1060
注册 Goodix Capacitive TouchScreen
```

说明：

- AVDD28/VDDIO 未在设备树中建模，驱动暂时使用 dummy regulator；
- `goodix_911_cfg.bin` 在本次驱动路径中是可选配置；
- 它们不是导致无触摸事件的直接原因；
- 真正的致命问题是 `request IRQ failed: -22`。

### 后续改进

正式产品化时可以：

- 根据原理图补充真实 regulator supply；
- 确认是否需要厂家提供的 GT911 配置固件；
- 检查休眠、唤醒和电源管理。

调试初期应优先处理真正导致 probe/IRQ 失败的错误。

---

## Bug 013：运行 `evtest` 并滑动一段时间后系统自动重启

### 现象

执行：

```bash
sudo evtest /dev/input/event6
```

触摸事件最初能够正常输出。继续点击或滑动一段时间后，SSH 连接断开，板卡随后重新启动。

最初怀疑：

- Goodix IRQ 中断风暴；
- 内核 panic；
- watchdog；
- 供电掉压；
- Goodix 驱动在持续触摸时崩溃。

### 日志证据

`pstore` 为空，没有保存 panic/Oops：

```text
pstore-critical.txt：空
```

上一次启动的 kernel journal 中没有：

```text
Kernel panic
Oops
BUG
Call Trace
soft lockup
hard lockup
```

系统发生的是完整、有序的 systemd 重启，而不是异常掉电。关键日志：

```text
sudo: COMMAND=/usr/bin/evtest /dev/input/event6
sddm-greeter: Hunspell dictionary is missing ...
sddm: Message received from greeter: Reboot
systemd-logind: System is rebooting.
systemd: Finished Reboot.
```

### 根因

`evtest` 默认只读取 input event，并不会独占输入设备。

因此同一份 GT911 触摸事件同时被：

1. `evtest` 读取并打印；
2. 图形登录管理器 SDDM 接收。

当前 SPI LCD 还没有显示画面，但 GT911 已经作为系统触摸屏输入设备注册。触摸坐标仍被映射到正在运行的 SDDM greeter。

持续点击或滑动时，实际在不可见的 SDDM 登录界面上点击到了“重启”按钮。SDDM 随后主动向 systemd 请求正常重启。

所以准确描述不是：

```text
evtest 导致内核崩溃
```

而是：

```text
evtest 未独占触摸设备，测试触摸同时操作了 SDDM，并点击了重启按钮。
```

### 解决方法一：让 evtest 独占设备

优先使用：

```bash
sudo evtest --grab /dev/input/event6
```

`--grab` 会通过 `EVIOCGRAB` 独占 input 设备。测试期间事件只交给 `evtest`，不会继续传给 SDDM、X11 或桌面环境。

使用：

```text
Ctrl+C
```

退出后，设备 grab 会被释放。

先检查当前 evtest 是否支持：

```bash
evtest --help
```

### 解决方法二：测试期间停止 SDDM

如果当前 `evtest` 不支持 `--grab`：

```bash
sudo systemctl stop sddm
sudo evtest /dev/input/event6
```

测试结束后：

```bash
sudo systemctl start sddm
```

如果显示管理器服务名称不是 `sddm`，可以检查：

```bash
systemctl status display-manager
```

### 安全的短时测试

```bash
sudo timeout 30s evtest --grab /dev/input/event6
```

这会：

- 独占触摸输入；
- 最多运行 30 秒；
- 避免触摸继续作用于图形登录界面；
- 避免忘记退出测试。

### 验证

使用 `--grab` 后持续点击和滑动：

- `evtest` 正常输出坐标；
- SDDM 不再收到触摸事件；
- 日志不再出现 `Message received from greeter: Reboot`；
- 系统不再因误触登录界面而重启。

### 最终状态

根因已确认，解决方案明确。这不是 Goodix 驱动、IRQ、watchdog或供电故障。

### 防止复发

在有图形桌面或登录管理器运行的系统中测试键盘、鼠标、按键和触摸屏时，优先使用：

```bash
evtest --grab
```

尤其是屏幕暂时没有画面时，不要假定触摸事件“只进入终端”。Linux input 设备默认可能同时被多个用户态程序读取。

---

## Bug 014：旧 LCD Overlay 把 RESET/DC 配置到了错误的 GPIO

### 现象

旧 ST7796S Overlay 的运行设备树中出现：

```dts
reset-gpios = <&pio 1 9 GPIO_ACTIVE_LOW>;
dc-gpios = <&pio 1 10 GPIO_ACTIVE_HIGH>;
```

按照主 PIO bank 编码推算，这对应 PB9/PB10，即 gpiochip0 line 41/42。最初可能误以为它们就是物理 Pin 13/15。

### 板端实测

执行：

```bash
sudo gpioinfo gpiochip0 | grep -Ei -C 2 \
    'PIN_12|line *37|line *41|line *42'
```

得到：

```text
gpiochip0 line 37 = PIN_12
gpiochip0 line 41 = PIN_8
gpiochip0 line 42 = PIN_10
```

继续检查 gpiochip1：

```bash
sudo gpioinfo gpiochip1 | grep -Ei -C 2 \
    'PIN_13|PIN_15|line *6|line *7'
```

得到：

```text
gpiochip1 line 6 = PIN_13
gpiochip1 line 7 = PIN_15
```

### 根因

旧 Overlay 使用了主 PIO 的 PB9/PB10，但屏幕实际控制线位于低功耗/R_PIO GPIO 控制器：

```text
LCD_RESET = PL6 = gpiochip1 line 6 = Pin 13
LCD_DC    = PL7 = gpiochip1 line 7 = Pin 15
```

PB9/PB10 实际对应物理 Pin 8/10，可能与 UART 等功能相关。错误操作 line 41/42 不但无法控制 LCD，还可能影响串口或其他外设。

### 用户态正确映射

```python
lcd_reset = GPIO("/dev/gpiochip1", 6, "out")
lcd_dc = GPIO("/dev/gpiochip1", 7, "out")
lcd_backlight = GPIO("/dev/gpiochip0", 37, "out")
```

### 正式设备树修复方向

正式 ST7796S Overlay 不应继续使用：

```dts
<&pio 1 9 ...>
<&pio 1 10 ...>
```

而应引用对应 gpiochip1 的 R_PIO 控制器，PL6/PL7 的准确设备树编码需要结合 A733 R_PIO binding 确认。按常见分 bank 写法，逻辑上应接近：

```dts
reset-gpios = <&r_pio 0 6 GPIO_ACTIVE_LOW>;
dc-gpios = <&r_pio 0 7 GPIO_ACTIVE_HIGH>;
```

正式编译前仍应以 A733 内核 DTS 和 binding 为准。

### 最终状态

用户态 GPIO 映射已通过 `gpioinfo` 确认。旧 LCD Overlay 判定为存在 GPIO 配置错误，后续不得直接复用。

### 防止复发

1. 设备树的 bank/pin 编号不能直接等同于物理排针编号。
2. GPIO 全局 offset 不能跨 gpiochip 混用。
3. 每个控制引脚都必须用 `gpioinfo` 的 `PIN_xx` 标签反向验证物理引脚。
4. 在控制 GPIO 前，先确认 line 未被串口、SPI、PWM 或其他驱动占用。

---

## Bug 015：普通用户已安装 spidev，但 `sudo python3` 提示模块缺失

### 现象

普通用户执行：

```bash
pip3 install spidev
```

输出：

```text
Requirement already satisfied: spidev in
/home/radxa/.local/lib/python3.9/site-packages
```

但执行点屏程序：

```bash
sudo python3 test_solid_color.py
```

仍然提示：

```text
Missing Python spidev module
```

### 根因

普通用户执行 `pip3 install` 时，模块被安装到：

```text
/home/radxa/.local/lib/python3.9/site-packages
```

而：

```bash
sudo python3
```

运行身份是 root。root 的 Python 默认不会读取 `radxa` 用户的
`~/.local` 路径。

因此：

```text
python3 -c "import spidev"       可能成功
sudo python3 -c "import spidev"  仍然失败
```

这属于 Python 环境隔离问题，不是 SPI 驱动或 `/dev/spidev1.0` 故障。

### 软件源情况

当前 apt 源更新成功，但：

```bash
apt-cache policy python3-spidev
```

返回：

```text
Unable to locate package python3-spidev
```

所以需要使用 pip 为实际执行程序的 root Python 安装模块。

### 解决

```bash
sudo -H python3 -m pip install spidev python-periphery
```

`-H` 让 sudo 使用 root 的 HOME，避免把 root 安装产生的缓存或配置写进
`/home/radxa`。

验证：

```bash
sudo python3 -c "import spidev; print(spidev.__file__)"
sudo python3 -c "from periphery import GPIO; print('periphery OK')"
```

### 更正式的替代方案

后续可以通过 udev/group 权限，让普通用户直接访问：

```text
/dev/spidev*
/dev/gpiochip*
```

这样可以不使用 sudo，并继续使用 `radxa` 用户的 `~/.local` Python 模块。
不过在首次硬件验证阶段，先让 `sudo python3` 的依赖完整更直接。

### 最终状态

安装到 root Python 环境后，`sudo python3` 可以正常导入模块。

---

## Bug 016：点屏程序正常发送颜色，但屏幕一直黑

### 现象

用户态程序正常执行：

```text
Opening /dev/spidev1.0 at 4000000 Hz
Displaying red
Displaying green
Displaying blue
Displaying white
Displaying black
Done
```

但屏幕一直黑。

程序使用了：

```text
--no-backlight-control
```

同时：

```bash
pgrep -af gpioset
```

显示：

```text
/usr/bin/gpioset -m time -s 31536000 gpiochip0 37=0
```

### 根因

PB5/gpiochip0 line 37 是 LCD_PWM。已有 `gpioset` 进程长期占用该 GPIO，
并明确输出：

```text
37=0
```

背光为高电平有效，因此逻辑 0 会关闭背光。

同时 `--no-backlight-control` 告诉 Python 程序不要申请或改变背光 GPIO，
所以程序即使成功发送 SPI 数据，也无法打开背光。

### 容易误判的地方

`gpioinfo` 显示：

```text
output active-high [used]
```

其中 `active-high` 描述的是 GPIO active polarity，不表示当前物理电平一定
为高。当前输出值应结合 consumer 命令或万用表判断。

### 解决

终止准确的旧 `gpioset` 进程，确认 line 37 释放，然后去掉
`--no-backlight-control`，由 Python 程序统一控制背光：

```bash
sudo kill <准确的gpioset PID>

sudo gpioinfo gpiochip0 | grep 'line  *37'

sudo python3 test_quadrants.py \
    --spi /dev/spidev1.0 \
    --speed 4000000 \
    --hold 30
```

### 验证

程序初始化完成后，line 37 被 Python 申请并置 1，背光亮起。随后再判断
ST7796S 是否真正显示四象限图案。

### 状态

最终成功显示四象限图案，SPI1、RESET、DC、背光、ST7796S 初始化序列、
RGB565 和 320×480 地址窗口均已通过验证。

---

## Bug 017：测试设置 30 秒，但程序结束后背光一直亮

### 现象

执行：

```bash
sudo python3 test_quadrants.py --hold 30
```

四象限成功显示。30 秒后程序输出 `Done` 并退出，但背光没有自动熄灭。

### 根因

`--hold 30` 表示程序保持测试图案 30 秒，不表示 GPIO 控制器会在 line
handle 关闭后自动输出低电平。

程序退出前，背光最后一次写入的是：

```text
gpiochip0 line 37 = 1
```

部分 GPIO 控制器/驱动在 handle 关闭后会继续锁存最后一个输出值，所以
仅调用 `GPIO.close()` 不保证 PB5 自动恢复为 0。

### 修复

在 `ST7796S.close()` 中，关闭 GPIO handle 前显式执行：

```python
self._backlight.write(False)
```

测试程序现在默认在正常退出或 `Ctrl+C` 清理时关闭背光。

如果希望退出后继续保持背光，可以使用：

```text
--keep-backlight-on
```

### 验证

重新上传更新后的 `st7796s.py`，执行：

```bash
sudo python3 test_quadrants.py \
    --spi /dev/spidev1.0 \
    --speed 4000000 \
    --hold 30
```

30 秒后程序退出，背光被明确写 0。

### 状态

已修复。这是 GPIO 输出锁存行为，不是测试进程没有退出。

---

## 通用 Bug 记录模板

以后发现新问题，可以复制以下模板：

```markdown
## Bug XXX：问题标题

### 环境

- 内核：
- DTBO：
- 硬件版本：
- 复现日期：

### 现象

命令、日志和可观察现象。

### 复现步骤

1.
2.
3.

### 排除项

- 已确认：
- 尚未确认：

### 根因

解释是哪一层出错，以及证据。

### 修复

记录代码、DTS 或命令。

### 验证

记录修复后日志和验收方法。

### 回退

记录如何恢复旧版本。

### 最终状态

- 已解决 / 临时规避 / 待解决

### 防止复发

记录自动检查、命名规则或测试方法。
```
