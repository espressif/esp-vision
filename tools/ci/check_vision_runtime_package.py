#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Validate the actual native Runtime archive without publishing it."""
import argparse
from pathlib import Path, PurePosixPath
import re
import tarfile

REQUIRED = {
    "CMakeLists.txt", "Kconfig", "idf_component.yml", "LICENSE", "README.md", "README.zh_CN.md",
    "include/esp_vision_runtime.h", "include/esp_vision_runtime_types.h", "include/vision_models.h",
    "src/vision_runtime.c", "src/vision_runtime_freertos.c", "src/vision_runtime_internal.h",
    "src/vision_models.cpp", "src/runtime_heap.h",
}
REQUIRED.update("examples/all_in_one/" + name for name in (
    "CMakeLists.txt", "partitions.csv", "sdkconfig.defaults", "README.md", "README.zh_CN.md",
    "main/CMakeLists.txt", "main/Kconfig.projbuild", "main/idf_component.yml", "main/main.cpp",
    "main/elf_identity.h", "main/native_console.c", "main/native_console.h", "main/rom_vfs.c", "main/rom_vfs.h",
    "main/tensor_metadata.cpp", "main/tensor_metadata.h",
))


def check_archive(path):
    files = {}
    with tarfile.open(path, "r:gz") as archive:
        for member in archive:
            name = PurePosixPath(member.name)
            if name.is_absolute() or ".." in name.parts:
                raise ValueError(f"Unsafe Runtime archive path: {name}")
            if member.isdir():
                continue
            if not member.isfile() or name.as_posix() in files:
                raise ValueError(f"Unexpected Runtime archive entry: {name}")
            if set(name.parts) & {".git", "build", "dist", "managed_components", "__pycache__"} or name.suffix in {
                    ".elf", ".bin", ".log", ".pyc", ".espdl", ".tflite", ".tgz"}:
                raise ValueError(f"Development artifact in Runtime: {name}")
            files[name.as_posix()] = archive.extractfile(member).read()
    if REQUIRED - files.keys():
        raise ValueError(f"Missing Runtime files: {sorted(REQUIRED - files.keys())}")
    for name in ("include/esp_vision_runtime.h", "include/esp_vision_runtime_types.h", "include/vision_models.h",
                 "src/vision_runtime.c", "src/vision_runtime_freertos.c"):
        if re.search(rb'#include\s*[<"](?:py/|esp_vision_libs)', files[name]):
            raise ValueError(f"Runtime core/public header has a language or algorithm dependency: {name}")
    if b"esp_vision_libs/model/model.h" not in files["src/vision_models.cpp"]:
        raise ValueError("Runtime model adapter is not using the public Libs contract")
    return {"files": len(files)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    print(check_archive(parser.parse_args().archive))


if __name__ == "__main__":
    main()
