#!/usr/bin/env python3
"""Draw labeled-by-position red/green/blue/white quadrants."""

import argparse
import time

from st7796s import add_common_arguments, open_from_arguments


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

    print("Expected: top-left red, top-right green, "
          "bottom-left blue, bottom-right white")
    with open_from_arguments(args) as display:
        display.initialize()
        half_width = display.width // 2
        half_height = display.height // 2
        display.fill_rect(0, 0, half_width, half_height, (255, 0, 0))
        display.fill_rect(
            half_width, 0,
            display.width - half_width, half_height,
            (0, 255, 0),
        )
        display.fill_rect(
            0, half_height,
            half_width, display.height - half_height,
            (0, 0, 255),
        )
        display.fill_rect(
            half_width, half_height,
            display.width - half_width,
            display.height - half_height,
            (255, 255, 255),
        )
        time.sleep(max(0.0, args.hold))
    print("Done")


if __name__ == "__main__":
    main()

