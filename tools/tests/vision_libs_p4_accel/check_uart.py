# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Read the native JPEG test result from the reset board's UART."""
import sys
import time

import serial


def check(port):
    with serial.Serial(port, 115200, timeout=1) as uart:
        deadline = time.monotonic() + 120
        while time.monotonic() < deadline:
            line = uart.readline().decode(errors='replace').strip()
            if not line:
                continue
            print(line)
            if line == 'ACCEL_PASS':
                return
            if 'ACCEL_FAIL' in line or 'Guru Meditation' in line:
                break
    raise SystemExit('Native JPEG test did not finish successfully')


if __name__ == '__main__':
    check(sys.argv[1])
