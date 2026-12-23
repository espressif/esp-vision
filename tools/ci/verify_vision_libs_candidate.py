#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Verify the Libs archive installed by the P4 consumer against its CI receipt."""

from hashlib import sha256
import json
import os
from pathlib import Path

import yaml

from check_vision_libs_package import check_archive


ROOT = Path(__file__).resolve().parents[2]
PACKAGE = ROOT / "build/native-libs-esp32p4/package"
NAME = "esp_vision_libs"


def verified_archive(package, commit):
    receipt = json.loads((package / "candidate-installation.json").read_text())
    if (not commit or receipt["source_sha"] != commit or receipt["profile"] != "libs"
            or receipt["target"] != "esp32p4" or set(receipt["installed"]) != {NAME}):
        raise ValueError("Expected the P4 Libs consumer receipt for this commit")
    record = receipt["installed"][NAME]
    version = yaml.safe_load((ROOT / "components" / NAME / "idf_component.yml").read_text())["version"]
    filename = f"{NAME}_{version}.tgz"
    if record["version"] != version or record["archive"] != filename:
        raise ValueError("Libs receipt does not match the component manifest")
    archive = package / "mirror/archives" / filename
    digest = sha256(archive.read_bytes()).hexdigest()
    if digest != record["archive_sha256"]:
        raise ValueError("Libs archive differs from the installed candidate")
    if check_archive(archive, expected_commit=commit)["version"] != version:
        raise ValueError("Libs archive version does not match the component manifest")
    print(f"Verified espressif/{NAME} {version} commit={commit} sha256={digest}", flush=True)
    return archive


if __name__ == "__main__":
    verified_archive(PACKAGE, os.environ["CI_COMMIT_SHA"])
