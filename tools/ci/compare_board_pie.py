# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check a complete same-board A1, B1, B2, A2 image acceleration run."""

import argparse
import hashlib
import json
import math
import re
import statistics
from pathlib import Path

COMMON = {"rgb_add", "gray_to_rgb", "rgb_to_gray", "gray_median", "gray_erode", "gray_dilate"}
RISCV = COMMON | {"rgb_erode", "rgb_dilate"}
S3 = COMMON | {"s3_gray_logic", "s3_rgb_logic", "s3_gray_threshold", "s3_gray_invert", "s3_rgb_invert"}
S3_BOARDS = {"ESP32_S3_EYE", "ESP32_S3_DEVKITC_UVC"}
OPERATIONS = {"ESP32_P4X_EYE": RISCV, "ESP32_S31_MOSAICO": RISCV, **dict.fromkeys(S3_BOARDS, S3)}


RISCV_FLAGS = {"RGB565_PIE", "CONVERSION_PIE", "MEDIAN_PIE", "MORPHOLOGY_PIE"}
S3_FLAGS = {"S3_BITWISE_PIE", "S3_INVERT_PIE", "S3_PIXEL_PIE", "S3_MEDIAN_PIE", "S3_MORPHOLOGY_PIE"}


def read_sdkconfig(path):
    values = {}
    for line in path.read_text().splitlines():
        enabled = re.fullmatch(r"(CONFIG_[A-Z0-9_]+)=(.*)", line)
        disabled = re.fullmatch(r"# (CONFIG_[A-Z0-9_]+) is not set", line)
        if enabled:
            name, value = enabled.groups()
        elif disabled:
            name, value = disabled[1], "n"
        else:
            continue
        if name in values and values[name] != value:
            raise ValueError(f"{path}: conflicting values for config entry {name}")
        values[name] = value
    if not values:
        raise ValueError(f"{path}: missing effective SDK configuration")
    return values


def artifact_digest(directory, relative_path):
    root = directory.resolve()
    path = (root / relative_path).resolve()
    if not path.is_relative_to(root):
        raise ValueError(f"{directory}: flash artifact outside build directory")
    with path.open("rb") as handle:
        return hashlib.file_digest(handle, "sha256").hexdigest()


def read_build(directory, board, version):
    identity = json.loads((directory / "release-build-identity.json").read_text())
    if (identity.get("schemaVersion") != 1 or identity.get("board") != board
            or identity.get("firmwareVersion") != version
            or not re.fullmatch("[0-9a-f]{40}", identity.get("sourceCommit", ""))):
        raise ValueError(f"{directory}: build identity does not match the target log")
    flash = json.loads((directory / "flasher_args.json").read_text())
    app = flash["app"]
    app_sha = artifact_digest(directory, app["file"])
    if app_sha != identity.get("appSha256"):
        raise ValueError(f"{directory}: app SHA-256 does not match the build identity")
    config = directory / "sdkconfig"
    if not config.is_file():
        config = directory / "debug/sdkconfig"
    return dict(
        version=version,
        source_commit=identity["sourceCommit"],
        app_sha256=app_sha,
        app_offset=int(app["offset"], 0),
        partitions_sha256=artifact_digest(directory, flash["partition-table"]["file"]),
        bootloader_sha256=artifact_digest(directory, flash["bootloader"]["file"]),
        sdkconfig_sha256=artifact_digest(directory, config.relative_to(directory)),
        config=read_sdkconfig(config),
    )


def verify_build_pair(baseline, candidate, benchmark):
    board = benchmark["board"]
    versions = benchmark["versions"]
    before = read_build(baseline, board, versions[0])
    after = read_build(candidate, board, versions[1])
    if before["source_commit"] != after["source_commit"]:
        raise ValueError("The baseline and accelerated builds must use the same source commit")
    if (before["app_offset"] != after["app_offset"]
            or before["partitions_sha256"] != after["partitions_sha256"]):
        raise ValueError("The application offset and partition bytes must match")
    if before["app_sha256"] == after["app_sha256"]:
        raise ValueError("The baseline and accelerated app binaries must differ")
    a_config, b_config = before.pop("config"), after.pop("config")
    names = S3_FLAGS if board in S3_BOARDS else RISCV_FLAGS
    expected = {f"CONFIG_ESP_VISION_LIBS_{name}" for name in names}
    changed = {key for key in a_config.keys() | b_config.keys() if a_config.get(key, "n") != b_config.get(key, "n")}
    if changed != expected:
        raise ValueError(f"Unexpected effective config delta. Missing {sorted(expected - changed)}, extra {sorted(changed - expected)}")
    if any(a_config.get(key, "n") != "n" or b_config.get(key) != "y" for key in expected):
        raise ValueError("Every planned option must change from disabled to enabled")
    return {"baseline": before, "candidate": after, "enabled_options": sorted(expected)}


def read_report(path):
    rows = [json.loads(line) for line in path.read_text().splitlines() if line.startswith("{")]
    records = [item for item in rows if item.get("check") == "board_pie_probe"]
    summaries = [item for item in rows if item.get("check") == "summary"]
    if (len(records) != 1 or len(summaries) != 1 or records[0].get("status") != "PASS"
            or any(summaries[0].get(key) != 0 for key in ("failed", "skipped", "blocked"))):
        raise ValueError(f"{path}: missing, duplicate or failed PIE report")
    data = records[0]["data"]
    identity = data["identity"]
    if identity.get("board") not in OPERATIONS or not identity.get("deviceId") or not identity.get("firmwareVersion"):
        raise ValueError(f"{path}: invalid device identity")
    if not isinstance(data.get("cpuHz"), int) or data["cpuHz"] <= 0:
        raise ValueError(f"{path}: invalid CPU frequency")
    expected = {(op, width, 48) for op in OPERATIONS[identity["board"]] for width in (160, 159)}
    runs = {}
    for sample in data["samples"]:
        key = (sample["op"], sample["width"], sample["height"])
        values = sample["microseconds"]
        if (key in runs or not re.fullmatch("[0-9a-f]{64}", sample["sha256"])
                or len(values) != 30 or any(type(value) is not int or value <= 0 for value in values)):
            raise ValueError(f"{path}: invalid sample {key}")
        runs[key] = sample
    if set(runs) != expected:
        raise ValueError(f"{path}: incomplete operation matrix")
    return (identity, data["cpuHz"], runs)


def percentiles(values):
    return (statistics.median(values), sorted(values)[math.ceil(len(values) * 0.95) - 1])


def compare(reports, *, improvement, p95_limit, noise_limit):
    identities, clocks, samples = zip(*reports)
    board, unit = identities[0]["board"], identities[0]["deviceId"]
    versions = [item["firmwareVersion"] for item in identities]
    if len({(item["board"], item["deviceId"]) for item in identities}) != 1 or len(set(clocks)) != 1:
        raise ValueError("All reports must use the same physical board and clock rate")
    if versions[0] == versions[1] or versions[0] != versions[3] or versions[1] != versions[2]:
        raise ValueError("Expected distinct A and B firmware identities in A1, B1, B2, A2 order")
    rows = []
    for key in sorted(samples[0]):
        items = [report[key] for report in samples]
        if len({item["sha256"] for item in items}) != 1:
            raise ValueError(f"Pixel mismatch for {key}")
        a1, b1, b2, a2 = [item["microseconds"] for item in items]
        a1_p50, a2_p50 = statistics.median(a1), statistics.median(a2)
        base50, base95 = percentiles(a1 + a2)
        next50, next95 = percentiles(b1 + b2)
        noise = abs(a1_p50 - a2_p50) / min(a1_p50, a2_p50)
        faster = statistics.median(b1) < a1_p50 and statistics.median(b2) < a2_p50
        delta50, delta95 = (next50 - base50) / base50, (next95 - base95) / base95
        status = "retest" if noise > noise_limit else "pass"
        if status == "pass" and (delta95 > p95_limit or (key[1] == 160 and (delta50 > -improvement or not faster))):
            status = "review"
        rows.append(dict(operation=key[0], width=key[1], height=key[2], status=status, output_sha256=items[0]["sha256"],
                         base_p50_us=base50, next_p50_us=next50, base_p95_us=base95, next_p95_us=next95,
                         delta_p50=delta50, delta_p95=delta95, noise=noise))
    return dict(board=board, deviceId=unit, cpuHz=clocks[0], versions=versions, cases=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", metavar="LOG", nargs=4, type=Path, help="Hardware-check logs in A1 B1 B2 A2 order")
    parser.add_argument("--baseline-build", type=Path, required=True)
    parser.add_argument("--candidate-build", type=Path, required=True)
    parser.add_argument("--p50-improvement", type=float, default=0.05)
    parser.add_argument("--p95-limit", type=float, default=0.05)
    parser.add_argument("--noise-limit", type=float, default=0.05)
    args = parser.parse_args()
    thresholds = (args.p50_improvement, args.p95_limit, args.noise_limit)
    if not all(0 <= value <= 1 for value in thresholds):
        parser.error("thresholds must be fractions between zero and one")
    try:
        report = compare(tuple(map(read_report, args.log)), improvement=thresholds[0],
                         p95_limit=thresholds[1], noise_limit=thresholds[2])
        report["builds"] = verify_build_pair(args.baseline_build, args.candidate_build, report)
    except (OSError, ValueError, KeyError, TypeError) as error:
        parser.error(str(error))
    print(json.dumps(report, indent=2))
    return 0 if all(case["status"] == "pass" for case in report["cases"]) else 1


if __name__ == "__main__":
    raise SystemExit(main())
