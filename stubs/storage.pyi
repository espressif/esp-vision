# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0

from __future__ import annotations


#: Report the persisted selection and the volume currently serving the Python root.
#: selected and active are "flash", "sd", or None. ready reports whether the current root admits Python I/O.
#: error is None or the ESP-IDF configuration read error name.
def primary() -> dict: ...

#: Select "flash" or "sd" as the primary volume for the next VM startup.
#: The selection sets / and the source of boot.py and main.py.
#: This saves a preference in NVS without resetting, copying or formatting user files.
def set_primary(volume: str) -> None: ...

#: Return non-destructive status and recovery guidance for flash or sd.
#: writer_reason reports an ownership or isolation reason when one is available.
#: volume: "flash" (default) or "sd".
def status(volume: str = "flash") -> dict: ...

#: Retry mounting without formatting or erasing any data, including when board policy disables automatic mounting.
#: Check ok and operation_error; after success, soft_reset_required requests an explicit soft reset to publish the Python mount.
#: volume: "flash" (default) or "sd".
def retry(volume: str = "flash") -> dict: ...

#: Explicitly initialize an unmounted flash data/FAT partition named ffat.
#: This destroys files and requires the literal confirm=True after user approval and any required backup.
#: Mounted volumes, legacy vfs, open handles, quarantined writers and online SD formatting are not supported.
#: Check ok, operation_error and soft_reset_required; failure never triggers automatic reboot or another format.
#: volume: "flash" (default); "sd" returns an unsupported operation result.
#: confirm: Must be the boolean True; omission, False and truthy strings are rejected before any write.
def format(volume: str = "flash", *, confirm: bool = False) -> dict: ...
