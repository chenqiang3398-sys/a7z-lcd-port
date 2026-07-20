#!/usr/bin/env python3
"""Draw eight vertical color bars."""

import argparse
import time

from st7796s import add_common_arguments, open_from_arguments


BARS = (
    (255, 255, 255),
    (255, 255, 0),
    (0, 255, 255),
    (0, 255, 0),
    (255, 0, 255),
    (255, 0, 0),
    (0, 0, 255),
    (0, 0, 0),
)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    add_common_arguments(parser)
    parser.add_argument(
        "--hold",
        type=float,
        default=10.0,
        help="Seconds to keep the test pattern visible (default: 10)",
    )
    args = parser.parse_args()

    print(f"Opening {args.spi} at {args.speed} Hz")
    with open_from_arguments(args) as display:
        display.initialize()
        bar_width = display.width // len(BARS)
        for index, color in enumerate(BARS):
            x = index * bar_width
            width = (
                display.width - x
                if index == len(BARS) - 1
                else bar_width
            )
            display.fill_rect(x, 0, width, display.height, color)
        time.sleep(max(0.0, args.hold))
    print("Done")


if __name__ == "__main__":
    main()

