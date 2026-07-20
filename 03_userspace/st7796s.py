#!/usr/bin/env python3
"""Userspace ST7796S driver for Luckfox 3.5-RPi-LCD-CTP on Cubie A7Z.

The panel initialization sequence is taken from the official Luckfox demo in:
  vebdor-demo/3inch5-RPi-LCD-CTP-RPI-Demo/st7796.py
and cross-checked against:
  vebdor-demo/St7796s/st7796s.bin

This module intentionally controls only the LCD. GT911 remains owned by the
kernel Goodix input driver.
"""

from __future__ import annotations

import argparse
import re
import time
from pathlib import Path
from typing import Iterable, Optional, Sequence, Tuple

try:
    import spidev
except ImportError as exc:  # pragma: no cover - target dependency
    raise SystemExit(
        "Missing Python spidev module in the current Python environment. "
        "Because this program normally runs with sudo, install it for root "
        "with: sudo -H python3 -m pip install spidev"
    ) from exc

try:
    from periphery import GPIO
except ImportError as exc:  # pragma: no cover - target dependency
    raise SystemExit(
        "Missing python-periphery. Install it with: "
        "sudo python3 -m pip install python-periphery"
    ) from exc


Color = Tuple[int, int, int]

WIDTH = 320
HEIGHT = 480

DEFAULT_SPI_DEVICE = "/dev/spidev1.0"
DEFAULT_SPEED_HZ = 4_000_000
DEFAULT_CHUNK_SIZE = 4096

DEFAULT_RESET_CHIP = "/dev/gpiochip1"
DEFAULT_RESET_LINE = 6   # PL6, physical Pin 13
DEFAULT_DC_CHIP = "/dev/gpiochip1"
DEFAULT_DC_LINE = 7      # PL7, physical Pin 15
DEFAULT_BL_CHIP = "/dev/gpiochip0"
DEFAULT_BL_LINE = 37     # PB5, physical Pin 12


# (command, data, delay_after_command_seconds)
# This is the official Luckfox panel-specific sequence. Do not replace the
# power, VCOM or gamma values with values from an unrelated ST7796S module.
LUCKFOX_INIT_SEQUENCE: Sequence[Tuple[int, bytes, float]] = (
    (0x11, b"", 0.120),  # Sleep Out
    (0x36, bytes((0x08,)), 0.0),  # MADCTL: portrait + BGR
    (0x3A, bytes((0x05,)), 0.0),  # 16-bit RGB565
    (0xF0, bytes((0xC3,)), 0.0),
    (0xF0, bytes((0x96,)), 0.0),
    (0xB4, bytes((0x01,)), 0.0),
    (0xB7, bytes((0xC6,)), 0.0),
    (0xC0, bytes((0x80, 0x45)), 0.0),
    (0xC1, bytes((0x13,)), 0.0),
    (0xC2, bytes((0xA7,)), 0.0),
    (0xC5, bytes((0x0A,)), 0.0),
    (0xE8, bytes((0x40, 0x8A, 0x00, 0x00, 0x29, 0x19, 0xA5, 0x33)), 0.0),
    (
        0xE0,
        bytes(
            (
                0xD0, 0x08, 0x0F, 0x06, 0x06, 0x33, 0x30,
                0x33, 0x47, 0x17, 0x13, 0x13, 0x2B, 0x31,
            )
        ),
        0.0,
    ),
    (
        0xE1,
        bytes(
            (
                0xD0, 0x0A, 0x11, 0x0B, 0x09, 0x07, 0x2F,
                0x33, 0x47, 0x38, 0x15, 0x16, 0x2C, 0x32,
            )
        ),
        0.0,
    ),
    (0xF0, bytes((0x3C,)), 0.0),
    (0xF0, bytes((0x69,)), 0.0),
    (0x21, b"", 0.0),    # Display Inversion On
    (0x11, b"", 0.100),  # Repeated by the official demo/bin
    (0x29, b"", 0.100),  # Display On
)


def parse_spidev_path(path: str) -> Tuple[int, int]:
    """Convert /dev/spidevB.C into the bus and chip-select integers."""
    match = re.fullmatch(r"/dev/spidev(\d+)\.(\d+)", path)
    if not match:
        raise ValueError(
            f"Invalid SPI device {path!r}; expected /dev/spidev<bus>.<cs>"
        )
    return int(match.group(1)), int(match.group(2))


def rgb565_bytes(color: Color) -> bytes:
    """Return one RGB888 color as big-endian RGB565 bytes."""
    red, green, blue = color
    if not all(0 <= value <= 255 for value in color):
        raise ValueError(f"RGB values must be in 0..255, got {color!r}")
    value = ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3)
    return bytes((value >> 8, value & 0xFF))


def image_to_rgb565(image) -> bytes:
    """Convert a Pillow image to the panel's big-endian RGB565 stream."""
    rgb = image.convert("RGB")
    output = bytearray(rgb.width * rgb.height * 2)
    index = 0
    for red, green, blue in rgb.getdata():
        value = ((red & 0xF8) << 8) | ((green & 0xFC) << 3) | (blue >> 3)
        output[index] = value >> 8
        output[index + 1] = value & 0xFF
        index += 2
    return bytes(output)


class ST7796S:
    """Minimal write-only ST7796S userspace driver."""

    def __init__(
        self,
        spi_device: str = DEFAULT_SPI_DEVICE,
        speed_hz: int = DEFAULT_SPEED_HZ,
        reset_chip: str = DEFAULT_RESET_CHIP,
        reset_line: int = DEFAULT_RESET_LINE,
        dc_chip: str = DEFAULT_DC_CHIP,
        dc_line: int = DEFAULT_DC_LINE,
        backlight_chip: str = DEFAULT_BL_CHIP,
        backlight_line: int = DEFAULT_BL_LINE,
        control_backlight: bool = True,
        backlight_off_on_close: bool = True,
        chunk_size: int = DEFAULT_CHUNK_SIZE,
    ) -> None:
        if speed_hz <= 0:
            raise ValueError("SPI speed must be positive")
        if chunk_size <= 0:
            raise ValueError("chunk_size must be positive")

        self.spi_device = spi_device
        self.speed_hz = speed_hz
        self.chunk_size = chunk_size
        self.width = WIDTH
        self.height = HEIGHT
        self.backlight_off_on_close = backlight_off_on_close

        self._spi = None
        self._reset = None
        self._dc = None
        self._backlight = None

        bus, chip_select = parse_spidev_path(spi_device)
        if not Path(spi_device).exists():
            raise FileNotFoundError(
                f"{spi_device} does not exist. Check the SPI1 spidev Overlay "
                "and run: ls -l /dev/spidev*"
            )

        try:
            self._reset = GPIO(reset_chip, reset_line, "out")
            self._dc = GPIO(dc_chip, dc_line, "out")
            if control_backlight:
                self._backlight = GPIO(backlight_chip, backlight_line, "out")

            self._reset.write(True)
            self._dc.write(True)
            if self._backlight is not None:
                self._backlight.write(False)

            self._spi = spidev.SpiDev()
            self._spi.open(bus, chip_select)
            self._spi.mode = 0
            self._spi.bits_per_word = 8
            self._spi.max_speed_hz = speed_hz
            self._spi.no_cs = False
        except Exception:
            self.close()
            raise

    def __enter__(self) -> "ST7796S":
        return self

    def __exit__(self, exc_type, exc_value, traceback) -> None:
        self.close()

    def close(self) -> None:
        if self._backlight is not None and self.backlight_off_on_close:
            try:
                # The controller may latch the last output after release.
                self._backlight.write(False)
            except Exception:
                pass
        if self._spi is not None:
            self._spi.close()
            self._spi = None
        for attribute in ("_backlight", "_dc", "_reset"):
            gpio = getattr(self, attribute)
            if gpio is not None:
                gpio.close()
                setattr(self, attribute, None)

    def set_backlight(self, enabled: bool) -> None:
        if self._backlight is None:
            raise RuntimeError("Backlight GPIO control was disabled")
        self._backlight.write(enabled)

    def hardware_reset(self) -> None:
        # Conservative timing: the official demo uses 10 ms per transition.
        self._reset.write(True)
        time.sleep(0.010)
        self._reset.write(False)
        time.sleep(0.020)
        self._reset.write(True)
        time.sleep(0.120)

    def _write(self, payload: bytes) -> None:
        if not payload:
            return
        for offset in range(0, len(payload), self.chunk_size):
            chunk = payload[offset : offset + self.chunk_size]
            if hasattr(self._spi, "writebytes2"):
                self._spi.writebytes2(chunk)
            else:  # Compatibility with older python-spidev packages.
                self._spi.xfer2(list(chunk))

    def command(self, command: int, data: bytes = b"") -> None:
        self._dc.write(False)
        self._write(bytes((command & 0xFF,)))
        if data:
            self._dc.write(True)
            self._write(data)

    def initialize(self, backlight_after_init: bool = True) -> None:
        self.hardware_reset()
        for command, data, delay in LUCKFOX_INIT_SEQUENCE:
            self.command(command, data)
            if delay:
                time.sleep(delay)
        if backlight_after_init and self._backlight is not None:
            self.set_backlight(True)

    def set_window(
        self, x_start: int, y_start: int, x_end: int, y_end: int
    ) -> None:
        if not (
            0 <= x_start <= x_end < self.width
            and 0 <= y_start <= y_end < self.height
        ):
            raise ValueError(
                f"Invalid window ({x_start}, {y_start})-({x_end}, {y_end}) "
                f"for {self.width}x{self.height}"
            )
        self.command(
            0x2A,
            bytes(
                (
                    x_start >> 8,
                    x_start & 0xFF,
                    x_end >> 8,
                    x_end & 0xFF,
                )
            ),
        )
        self.command(
            0x2B,
            bytes(
                (
                    y_start >> 8,
                    y_start & 0xFF,
                    y_end >> 8,
                    y_end & 0xFF,
                )
            ),
        )
        self.command(0x2C)

    def write_pixels(self, payload: bytes) -> None:
        if len(payload) % 2:
            raise ValueError("RGB565 payload length must be even")
        self._dc.write(True)
        self._write(payload)

    def fill_rect(
        self,
        x: int,
        y: int,
        width: int,
        height: int,
        color: Color,
    ) -> None:
        if width <= 0 or height <= 0:
            raise ValueError("Rectangle dimensions must be positive")
        self.set_window(x, y, x + width - 1, y + height - 1)
        pixel = rgb565_bytes(color)
        pixels_per_chunk = max(1, self.chunk_size // 2)
        block = pixel * pixels_per_chunk
        remaining = width * height
        self._dc.write(True)
        while remaining:
            count = min(remaining, pixels_per_chunk)
            self._write(block if count == pixels_per_chunk else pixel * count)
            remaining -= count

    def fill(self, color: Color) -> None:
        self.fill_rect(0, 0, self.width, self.height, color)

    def show_image(self, image) -> None:
        if image.size != (self.width, self.height):
            raise ValueError(
                f"Image must be {self.width}x{self.height}, got "
                f"{image.width}x{image.height}"
            )
        self.set_window(0, 0, self.width - 1, self.height - 1)
        self.write_pixels(image_to_rgb565(image))


def add_common_arguments(parser: argparse.ArgumentParser) -> None:
    parser.add_argument(
        "--spi",
        default=DEFAULT_SPI_DEVICE,
        help=f"SPI device (default: {DEFAULT_SPI_DEVICE})",
    )
    parser.add_argument(
        "--speed",
        type=int,
        default=DEFAULT_SPEED_HZ,
        help=f"SPI clock in Hz (default: {DEFAULT_SPEED_HZ})",
    )
    parser.add_argument(
        "--no-backlight-control",
        action="store_true",
        help="Do not request gpiochip0 line 37; use if backlight is controlled elsewhere",
    )
    parser.add_argument(
        "--keep-backlight-on",
        action="store_true",
        help="Leave the backlight high when the program exits",
    )
    parser.add_argument(
        "--reset-chip", default=DEFAULT_RESET_CHIP
    )
    parser.add_argument(
        "--reset-line", type=int, default=DEFAULT_RESET_LINE
    )
    parser.add_argument(
        "--dc-chip", default=DEFAULT_DC_CHIP
    )
    parser.add_argument(
        "--dc-line", type=int, default=DEFAULT_DC_LINE
    )
    parser.add_argument(
        "--backlight-chip", default=DEFAULT_BL_CHIP
    )
    parser.add_argument(
        "--backlight-line", type=int, default=DEFAULT_BL_LINE
    )


def open_from_arguments(args: argparse.Namespace) -> ST7796S:
    return ST7796S(
        spi_device=args.spi,
        speed_hz=args.speed,
        reset_chip=args.reset_chip,
        reset_line=args.reset_line,
        dc_chip=args.dc_chip,
        dc_line=args.dc_line,
        backlight_chip=args.backlight_chip,
        backlight_line=args.backlight_line,
        control_backlight=not args.no_backlight_control,
        backlight_off_on_close=not args.keep_backlight_on,
    )
