#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check the actual Component Manager archive before distribution (no upload)."""
import argparse
import json
from pathlib import Path, PurePosixPath
import re
import tarfile

REQUIRED = {
    "CMakeLists.txt", "Kconfig", "idf_component.yml", "LICENSE", "README.md",
    "README.zh_CN.md", "CHANGELOG.md", "THIRD_PARTY_NOTICES.md",
    "include/esp_vision_libs.h", "include/esp_vision_libs_types.h",
    "include/esp_vision_libs_context.h",
    "include/esp_vision_libs/image/types.h", "include/esp_vision_libs/model/tensor.h",
    "include/esp_vision_libs/image/transform.h", "include/esp_vision_libs/image/filter.h",
    "include/esp_vision_libs/image/math.h", "include/esp_vision_libs/image/draw.h",
    "include/esp_vision_libs/image/statistics.h",
    "include/esp_vision_libs/task/blob.h", "include/esp_vision_libs/task/geometry.h",
    "include/esp_vision_libs/task/tag.h", "include/esp_vision_libs/task/template.h",
    "include/esp_vision_libs/task/classification.h", "include/esp_vision_libs/task/detection.h",
    "include/esp_vision_libs/task/pose.h", "include/esp_vision_libs/task/ocr.h",
    "include/esp_vision_libs/task/barcode.h",
    "include/esp_vision_libs/image/codec.h",
    "include/esp_vision_libs/model/model.h", "include/esp_vision_libs/task/tracking.h",
    "include/esp_vision_libs/task/results.h", "include/esp_vision_libs/task/result_allocator.h",
    "src/capabilities.c", "src/context.c", "src/image_view.c", "src/model/execution_mode.c",
    "src/evl_resource.h", "src/validation_core.h",
    "src/image/validation_image.h", "src/image/validation_area.h",
    "src/evl_utf8.c", "src/evl_utf8.h",
    "src/image/image.cmake", "src/evl_fill.h", "src/image/evl_yuv422.h",
    "src/backends/p4_jpeg/encoder.c",
    "src/backends/hw_jpeg/decoder.c",
    "src/image/image_backend.h", "src/image/image_layout.c",
    "src/backends/imlib/image/image_color.c",
    "src/image/codec_backend.h", "src/image/image_codec.c", "src/image/jpeg_validate.c",
    "src/backends/imlib/codec/image_codec.c",
    "src/task/image_features_backend.h", "src/task/feature_allocator.h",
    "src/task/image_features.c", "src/task/image_blobs.c",
    "src/backends/imlib/task/image_features.c", "src/backends/imlib/task/image_blobs.c",
    "src/backends/imlib/image/image_statistics.c",
    "src/backends/imlib/image/image_math.c",
    "src/backends/imlib/image/image_drawing.c",
    "src/backends/imlib/image/image_transform.c",
    "src/backends/imlib/image/image_filters.c",
    "cmake/tflite_oom.cmake", "cmake/tflite_oom_state.hpp",
    "src/backends/imlib/port/evl_imlib_scope.h",
    "src/model/model_validation.h", "src/task/classifier.cpp", "src/task/detector.cpp", "src/task/detector_validation.hpp",
    "src/task/postprocess.hpp", "src/backends/esp_dl/postprocess.cpp",
    "src/task/barcode.cpp", "src/task/barcode_backend.hpp", "src/backends/zxing/barcode.cpp",
    "src/task/tracking.cpp", "src/task/tracking_backend.hpp", "src/backends/esp_dl/tracking/tracker.cpp",
    "src/backends/esp_dl/tracking/nanotrack.cpp",
    "src/model/preprocess_shared.hpp", "src/backends/esp_dl/preprocess.cpp",
    "src/backends/imlib/third_party/upstream/apriltag.c",
    "src/backends/imlib/third_party/upstream/qrcode.c",
    "src/backends/esp_dl/third_party/espdl_schema/LICENSE",
    "src/backends/esp_dl/third_party/espdl_schema/LICENSE.flatbuffers",
    "src/backends/esp_dl/third_party/espdl_schema/espdl_generated.h",
    "src/backends/esp_dl/third_party/espdl_schema/flatbuffers/flatbuffers.h",
    "src/backends/esp_dl/third_party/espdl_schema/flatbuffers/verifier.h",
    "src/backends/zxing/third_party/zxing-cpp/LICENSE",
    "src/backends/zxing/third_party/zxing-cpp/core/CMakeLists.txt",
    "src/backends/zxing/third_party/zxing-cpp/core/src/ReadBarcode.cpp",
    "src/backends/zxing/third_party/zxing-cpp/core/src/libzueci/zueci.c",
    "examples/image_processing/CMakeLists.txt",
    "examples/image_processing/README.md",
    "examples/image_processing/README.zh_CN.md",
    "examples/image_processing/main/CMakeLists.txt",
    "examples/image_processing/main/main.c",
    "examples/image_processing/main/idf_component.yml",
    "examples/image_processing/sdkconfig.defaults",
    "examples/image_processing/sdkconfig.p4-vector",
    "examples/image_processing/sdkconfig.s3-vector",
    "examples/image_processing/sdkconfig.s31-vector",
    "examples/model_inference/CMakeLists.txt",
    "examples/model_inference/README.md",
    "examples/model_inference/README.zh_CN.md",
    "examples/model_inference/main/CMakeLists.txt",
    "examples/model_inference/main/main.cpp",
    "examples/model_inference/main/idf_component.yml",
    "examples/model_inference/sdkconfig.defaults",
}
ZXING_EXCLUDED = ("wrappers/", "test/", "example/", "docs/", "zint/", "core/src/libzint/")
DOCUMENTS = ("README.md", "README.zh_CN.md", "THIRD_PARTY_NOTICES.md",
             "examples/image_processing/README.md", "examples/image_processing/README.zh_CN.md",
             "examples/model_inference/README.md", "examples/model_inference/README.zh_CN.md")


def check_header_reference(files):
    """Check documentation on the declarations actually shipped, not a copy."""
    prototype = re.compile(r"^(?:esp_vision_libs_status_t|bool) (esp_vision_libs_\w+)\((.*?)\);", re.M | re.S)
    for name, data in files.items():
        if not (name.startswith("include/") and name.endswith(".h")):
            continue
        source = data.decode()
        if "@file" not in source:
            raise ValueError(f"Missing public-header overview: {name}")
        for match in prototype.finditer(source):
            prefix = source[:match.start()].rstrip()
            start = prefix.rfind("/**")
            comment = prefix[start:] if start >= 0 else ""
            if not comment.endswith("*/") or "@brief" not in comment or "@return" not in comment:
                raise ValueError(f"Missing function reference: {match[1]}")
            documented = re.findall(r"@param(?:\[[^\]]+\])?\s+(\w+)", comment)
            parameters = [re.search(r"(\w+)\s*$", item.strip())[1] for item in match[2].split(",")]
            if documented != parameters:
                raise ValueError(f"Parameter reference differs from declaration: {match[1]}")


def check_archive(path, *, expected_commit=None):
    files = {}
    with tarfile.open(path, "r:gz") as archive:
        for member in archive:
            name = PurePosixPath(member.name)
            if name.is_absolute() or ".." in name.parts:
                raise ValueError(f"Unsafe archive path: {member.name}")
            if member.isdir():
                continue
            if not member.isfile():
                raise ValueError(f"Links and special files are not distributable: {name}")
            key = name.as_posix()
            if key in files:
                raise ValueError(f"Duplicate archive file: {key}")
            parts = set(name.parts)
            if parts & {".git", ".github", ".gitmodules", "build", "dist", "managed_components", "__pycache__"}:
                raise ValueError(f"Development artifact: {key}")
            if name.name in {"sdkconfig", "sdkconfig.old", "dependencies.lock"} or name.suffix in {".bin", ".elf", ".log", ".pyc", ".tgz"}:
                raise ValueError(f"Generated artifact: {key}")
            if key in {"include/esp_vision_libs_media.h", "MEDIA.md", "src/api/media_disabled.c"} or key.startswith("src/media/"):
                raise ValueError(f"Firmware display implementation is not distributable with Libs: {key}")
            if key in {"include/esp_vision_libs/core/frame.h", "include/esp_vision_libs/core/executor.h"} or re.fullmatch(
                    r"src/(?:(?:core|port)/)?(frame|(?:idf_)?executor(?:_\w+)?)\.[ch]", key):
                raise ValueError(f"Consumer frame/executor implementation is not distributable with Libs: {key}")
            prefix = "src/backends/zxing/third_party/zxing-cpp/"
            if key.startswith(prefix) and key[len(prefix):].startswith(ZXING_EXCLUDED):
                raise ValueError(f"Excluded ZXing distribution content: {key}")
            # No bundled models, datasets or large test-image payloads.
            if name.suffix.lower() in {".espdl", ".tflite", ".png", ".jpg", ".jpeg", ".gif"}:
                raise ValueError(f"Unexpected binary asset: {key}")
            if member.size > 16 * 1024 * 1024:
                raise ValueError(f"Unexpected oversized file: {key}")
            files[key] = archive.extractfile(member).read()
    missing = REQUIRED - files.keys()
    if missing:
        raise ValueError("Missing package files: " + ", ".join(sorted(missing)))
    check_header_reference(files)
    manifest = files["idf_component.yml"].decode()
    if expected_commit is not None:
        import yaml
        info = yaml.safe_load(manifest).get("repository_info")
        if info != {"commit_sha": expected_commit, "path": "components/esp_vision_libs"}:
            raise ValueError("Libs archive source does not match the current commit and component path")
    version = re.search(r'^version:\s*[\'"]?([^\s\'"]+)', manifest, re.M)
    if not version:
        raise ValueError("Missing component version")
    api = files["src/capabilities.c"].decode()
    function = api[api.index("esp_vision_libs_status_t esp_vision_libs_get_version("):]
    numbers = re.search(r"\{\s*(\d+),\s*(\d+),\s*(\d+)\s*\}", function)
    if not numbers or ".".join(numbers.groups()) != version[1]:
        raise ValueError("Manifest and C API versions differ")
    image_manifest = files["src/image/image.cmake"].decode()
    for group in ("IMAGE", "FEATURES", "CODEC"):
        sources = re.search(rf"set\(EVL_{group}_SOURCES\s+(.*?)\)", image_manifest, re.S)
        if not sources:
            raise ValueError(f"Native source manifest has no {group} sources")
        for source in sources[1].split():
            if source not in files:
                raise ValueError(f"Missing native compilation input: {source}")
    for document in DOCUMENTS:
        for link in re.findall(r"\]\(([^)]+)\)", files[document].decode()):
            if "://" in link or link.startswith("#"):
                continue
            target = PurePosixPath(document).parent / link.split("#", 1)[0]
            if ".." in target.parts or target.is_absolute() or target.as_posix() not in files:
                raise ValueError(f"Non-portable documentation link: {document}: {link}")
    for example in ("image_processing", "model_inference"):
        example_manifest = files[f"examples/{example}/main/idf_component.yml"].decode()
        if not re.search(r'^  espressif/esp_vision_libs: *"[\^\d][^"]*"\s*$', example_manifest, re.M):
            raise ValueError(f"Example must declare its registry dependency: {example}")
    return {"version": version[1], "files": len(files),
            "uncompressed_bytes": sum(map(len, files.values())), "archive_bytes": Path(path).stat().st_size}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(check_archive(args.archive), indent=2))
    except (ValueError, KeyError, tarfile.TarError) as error:
        parser.exit(1, f"Package validation failed: {error}\n")


if __name__ == "__main__":
    main()
