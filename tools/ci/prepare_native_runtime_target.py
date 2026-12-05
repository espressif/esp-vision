#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Record the connected board and app-only preparation for a Runtime target test."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
import re
import subprocess

from check_native_runtime_target import TARGETS, check, read_record, tty_identity, verify_artifact


def prepare_console(endpoint, kind, board_id, interface_receipt):
    check(endpoint.is_absolute() and endpoint.is_char_device(), "The console endpoint must be a connected tty")
    raw = subprocess.check_output(["udevadm", "info", "--query=property", "--name", endpoint])
    interface_id, devname = tty_identity(raw, kind, board_id)
    check(Path(devname).resolve() == endpoint.resolve(), "The enumerated tty differs from the selected console")
    with interface_receipt.open("xb") as file:
        file.write(raw)
    return {"kind": kind, "endpoint": str(endpoint), "interface_id": interface_id,
            "interface_receipt_sha256": sha256(raw).hexdigest()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-sha", required=True)
    parser.add_argument("--target", choices=tuple(TARGETS), required=True)
    parser.add_argument("--profile", choices=("all-in-one", "runtime-target"), required=True)
    parser.add_argument("--install-receipt", type=Path, required=True)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--sdkconfig", type=Path, required=True)
    parser.add_argument("--identity-receipt", type=Path, required=True)
    parser.add_argument("--running-partition", type=Path, required=True)
    parser.add_argument("--console-endpoint", type=Path, required=True)
    parser.add_argument("--interface-receipt", type=Path, required=True)
    parser.add_argument("--preparation-receipt", type=Path, required=True)
    parser.add_argument("--p4-cache", nargs=2, type=lambda value: int(value, 0), metavar=("BYTES", "LINE"),
                        help="Verified L2 size and line size of the already installed P4 bootloader")
    args = parser.parse_args()
    if args.profile == "all-in-one" and args.target != "esp32p4":
        parser.error("The five-model profile is for esp32p4")

    try:
        _, expected_board, expected_console = TARGETS[args.target]
        install = json.loads(args.install_receipt.read_text())
        artifact = verify_artifact(install, args.app, args.source_sha, args.profile, args.target)
        sdkconfig = args.sdkconfig.read_bytes()
        sdk_hash = sha256(sdkconfig).hexdigest()
        check(sdk_hash == install["sdkconfig_sha256"], "Configuration differs from the installation receipt")
        config = dict(re.findall(r"^(CONFIG_[A-Z0-9_]+)=(.*)$", sdkconfig.decode(), re.M))
        if args.target == "esp32p4":
            cache = [int(config[key], 0) for key in ("CONFIG_CACHE_L2_CACHE_SIZE", "CONFIG_CACHE_L2_CACHE_LINE_SIZE")]
            check(cache == args.p4_cache, "Application and installed P4 bootloader L2 cache differ")
            check(config.get("CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG") == "y", "P4 target requires the USB Serial/JTAG console")
        else:
            check(config.get("CONFIG_ESP_CONSOLE_UART") == "y" and config.get("CONFIG_ESP_CONSOLE_UART_NUM") == "0",
                  "The selected target requires the UART0 console")

        identity, identity_hash = read_record(args.identity_receipt)
        check(identity["schemaVersion"] == 1 and identity["command"] == "inspect" and identity["ok"] is True,
              "A fresh ESP-VISION inspection record is required")
        device = identity["result"]["identity"]
        check(device["board"] == expected_board and isinstance(device["deviceId"], str) and device["deviceId"].strip(),
              "Device identity does not match the required board")
        partition, partition_hash = read_record(args.running_partition)
        check(isinstance(partition, list) and len(partition) == 6, "Invalid running partition record")
        kind, subtype, offset, capacity, name, encrypted = partition
        check((kind, subtype, offset, name, encrypted) == (0, 0, 0x10000, "factory", False),
              "Expected the running unencrypted factory application at 0x10000")
        check(isinstance(capacity, int) and capacity >= args.app.stat().st_size, "Test app exceeds the running partition")
        console = prepare_console(args.console_endpoint, expected_console, device["deviceId"], args.interface_receipt)
        preparation = {"schema_version": 1, "status": "PASS", "board": expected_board,
                       "board_id": device["deviceId"], "source_sha": args.source_sha, "target": args.target,
                       "profile": args.profile, "sdkconfig_sha256": sdk_hash,
                       "identity_receipt_sha256": identity_hash, "console": console,
                       "partition": partition, "running_partition_sha256": partition_hash,
                       "installed_p4_cache": args.p4_cache, **artifact}
        with args.preparation_receipt.open("x", encoding="utf-8") as file:
            file.write(json.dumps(preparation, indent=2) + "\n")
    except (OSError, KeyError, TypeError, ValueError, subprocess.CalledProcessError) as exc:
        parser.exit(1, f"Preparation failed: {exc}\n")


if __name__ == "__main__":
    main()
