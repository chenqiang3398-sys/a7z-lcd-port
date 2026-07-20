#!/usr/bin/env python3
"""Display a local image after fitting it to the 320x480 panel."""

import argparse
import time
from pathlib import Path

try:
    from PIL import Image
except ImportError as exc:
    raise SystemExit(
        "Missing Pillow. Install it with: sudo apt install python3-pil"
    ) from exc

from st7796s import HEIGHT, WIDTH, add_common_arguments, open_from_arguments


try:
    RESAMPLE_LANCZOS = Image.Resampling.LANCZOS
except AttributeError:
    # Pillow versions shipped by Debian 11 expose filters directly on Image.
    RESAMPLE_LANCZOS = Image.LANCZOS


def contain_image(source):
    """Pillow-version-independent equivalent of ImageOps.contain()."""
    image = source.copy()
    image.thumbnail((WIDTH, HEIGHT), RESAMPLE_LANCZOS)
    canvas = Image.new("RGB", (WIDTH, HEIGHT), (0, 0, 0))
    canvas.paste(
        image,
        ((WIDTH - image.width) // 2, (HEIGHT - image.height) // 2),
    )
    return canvas


def cover_image(source):
    """Pillow-version-independent equivalent of ImageOps.fit()."""
    scale = max(WIDTH / source.width, HEIGHT / source.height)
    resized_width = max(WIDTH, int(round(source.width * scale)))
    resized_height = max(HEIGHT, int(round(source.height * scale)))
    image = source.resize(
        (resized_width, resized_height),
        RESAMPLE_LANCZOS,
    )
    left = (resized_width - WIDTH) // 2
    top = (resized_height - HEIGHT) // 2
    return image.crop((left, top, left + WIDTH, top + HEIGHT))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    add_common_arguments(parser)
    parser.add_argument("image", type=Path, help="PNG/JPEG/BMP image path")
    parser.add_argument(
        "--fit",
        choices=("contain", "cover", "stretch"),
        default="contain",
        help="Resize policy (default: contain)",
    )
    parser.add_argument(
        "--hold",
        type=float,
        default=10.0,
        help="Seconds to keep the image visible (default: 10)",
    )
    args = parser.parse_args()

    if not args.image.is_file():
        parser.error(f"Image does not exist: {args.image}")

    with Image.open(args.image) as source:
        source = source.convert("RGB")
        if args.fit == "contain":
            image = contain_image(source)
        elif args.fit == "cover":
            image = cover_image(source)
        else:
            image = source.resize((WIDTH, HEIGHT), RESAMPLE_LANCZOS)

    print(f"Opening {args.spi} at {args.speed} Hz")
    with open_from_arguments(args) as display:
        display.initialize()
        display.show_image(image)
        time.sleep(max(0.0, args.hold))
    print("Done")


if __name__ == "__main__":
    main()
