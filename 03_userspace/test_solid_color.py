#!/usr/bin/env python3
"""Cycle through full-screen solid colors on the ST7796S."""

import argparse
import time

from st7796s import add_common_arguments, open_from_arguments


COLORS = (
    ("red", (255, 0, 0)),
    ("green", (0, 255, 0)),
    ("blue", (0, 0, 255)),
    ("white", (255, 255, 255)),
    ("black", (0, 0, 0)),
)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    add_common_arguments(parser)
    parser.add_argument(
        "--hold",
        type=float,
        default=2.0,
        help="Seconds to hold each color (default: 2)",
    )
    parser.add_argument(
        "--loops",
        type=int,
        default=1,
        help="Number of red/green/blue/white/black cycles (default: 1)",
    )
    args = parser.parse_args()
    if args.hold < 0 or args.loops <= 0:
        parser.error("--hold must be >= 0 and --loops must be > 0")

    print(f"Opening {args.spi} at {args.speed} Hz")
    with open_from_arguments(args) as display:
        display.initialize()
        for _ in range(args.loops):
            for name, color in COLORS:
                print(f"Displaying {name}")
                display.fill(color)
                time.sleep(args.hold)
    print("Done")


if __name__ == "__main__":
    main()

