#!/usr/bin/env python3
"""Inspect the stm32h503 updater app, capsule and SRAM flash/ECC closure."""
import argparse
from check_arm_updater import check

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory")
    parser.add_argument("variant", choices=('linnea', 'keychip'))
    args = parser.parse_args()
    check(args.directory, "stm32h503", args.variant)
