#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Verify F5 replay receipts against the archived 9abf7975 Mosaico run."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import statistics
import subprocess

REFERENCE_COMMIT = "9abf797536adf93a906c42b7045af3439dc13d8f"
REFERENCE_HASH = "214cce0cf431d00bce9047b81ae82603c43dbdad21e31dfc29f7cc07872513b8"
ASSETS_HASH = "b43707be9c10aa687e851c73fda67558c1c953ae9f839e9421f72da260d25d48"
FIXTURES = {
    "verify-mikan.py": "44b27be6b4657632c30c6208178c2eeb40c746b1d28fa3cf1e177887da241514",
    "mikan-replay.py": "77dbe0a2462fa35ed4bc9c8f59cff3af635aa7eb1b82da1cbb4ba1f57ec25ccc",
    "mikan-layers.py": "10bb404e3f463cc7dabd1998fac8fc1cc9ce386420800026c235285d9885d1b9",
    "mikan-crop.py": "071bec561c08877bef7fbbe2197e0501c7994a04e4cced9abd679d6351745f86",
    "mikan-phase.py": "6def6b70057a4998928aa73a67a5353f9e71b127fd922f8389f242b9cc8e35d5",
}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def pinned(path, expected):
    data = path.read_bytes()
    require(hashlib.sha256(data).hexdigest() == expected, f"SHA-256 mismatch for {path.name}")
    return data


def output(directory, stem):
    envelope = json.loads((directory / f"{stem}.json").read_text())
    result = envelope.get("result", {})
    require(envelope.get("ok") is True and result.get("ok") is True
            and result.get("outputTruncated") is False, f"{stem} did not complete with intact output")
    events = [json.loads(row) for row in (directory / f"{stem}.ndjson").read_text().splitlines()]
    require(not any(event.get("truncated") for event in events), f"{stem} contains truncated output")
    return "".join(event["data"] for event in events if event.get("event") == "python.output").splitlines()


def values(lines, marker):
    prefix = marker + " "
    return [json.loads(line[len(prefix):]) for line in lines if line.startswith(prefix)]


def completed(lines, marker):
    require(lines.count(marker) == 1, f"missing or repeated completion marker {marker}")


def decode_replay(directory):
    replay = output(directory, "mikan")
    layers = output(directory, "layers")
    eyes = output(directory, "eye")
    phase = output(directory, "phase")
    for lines, marker in ((replay, "WINDOW_DONE 125"), (layers, "LAYER_DONE"),
                          (eyes, "EYE_ROI_PASS 72"), (phase, "PHASE_DONE"), (phase, "BOUND_DONE")):
        completed(lines, marker)

    rows = values(replay, "ROW")
    steps = [list(map(int, line.split()[1:])) for line in replay if line.startswith("STEP ")]
    require([r[0] for r in rows] == [r[0] for r in steps] == list(range(125)), "incomplete replay timeline")
    input_rows = [line for line in replay if line.startswith("INPUT ")]
    require(len(input_rows) == 7, "expected seven replay input records")
    draw_rows = values(layers, "LAYER")
    eye_rows = [line for line in eyes if line.startswith("EYE_HASH ")]
    phase_rows = values(phase, "PHASE")
    bound_rows = values(phase, "BOUND")

    require(len(draw_rows) == 140, "expected 140 drawing records")
    require([int(line.split()[1]) for line in eye_rows] == list(range(1, 73)), "expected 72 ordered eye crops")
    require([row[0] for row in phase_rows] == ["A", "B"], "PFLD tensor phases are incomplete or reordered")
    require(len(bound_rows) == 44 and all(row[3] is True for row in bound_rows),
            "expected 44 successful bounded view records")

    measurements = {}
    heaps = values(replay, "HEAP")
    for mode, name in enumerate(("cat", "overlay", "raw")):
        begin, end = mode * 40 + 10, (mode + 1) * 40
        timings = [row[4] for row in rows[begin:end]]
        loop = [row[1] for row in steps[begin:end]]
        require(all(row[1] == mode and row[10] is False for row in rows[begin:end]), f"{name} mode or USB state differs")
        require(all(v > 0 for v in timings + loop), f"{name} timing sample is missing")
        samples = [sample for index, sample in heaps if begin <= index < end]
        require(samples, f"{name} heap sample is missing")
        measurements[name] = {
            "measuredFrames": 30,
            "processingP50Ms": statistics.median(timings),
            "processingP95Ms": sorted(timings)[math.ceil(len(timings) * .95) - 1],
            "loopFps": round(30000 / sum(loop), 3),
            "heapFreeSampledMin": [min(row[i][0] for row in samples) for i in (0, 1)],
            "heapLargestSampledMin": [min(row[i][1] for row in samples) for i in (0, 1)],
        }
    return {
        "input": input_rows,
        "tracking": [row[1:4] + [row[14]] for row in rows],
        "layers": [row[:4] + [row[-1]] for row in draw_rows],
        "eyes": eye_rows,
        "phase": [row[:3] for row in phase_rows],
        "bounded": [row[:2] + row[3:] for row in bound_rows],
    }, measurements


def check_identity(run, source, app_sha):
    artifact = json.loads((run / "artifact.json").read_text())
    envelope = json.loads((run / "identity.json").read_text())
    identity = envelope["result"]["identity"]
    require(re.fullmatch(r"[a-f0-9]{40}", source) and re.fullmatch(r"[a-f0-9]{64}", app_sha),
            "provide full expected firmware commit and app SHA-256")
    require(artifact["sourceCommit"] == source and artifact["appSha256"] == app_sha,
            "candidate provenance differs from the requested artifact")
    require(envelope.get("ok") is True and identity.get("board") == "ESP32_S31_MOSAICO"
            and identity.get("firmwareVersion") == artifact["firmwareVersion"] and identity.get("deviceId"),
            "candidate Mosaico identity does not match the artifact")
    require([line for line in output(run, "app") if line.startswith("APP_SHA ")] == [f"APP_SHA {app_sha}"],
            "running app digest does not match the requested artifact")
    return identity


def check_assets(run, expected):
    lines = output(run, "assets")
    completed(lines, "MIKAN_INPUTS_PASS")
    entries = [line.removeprefix("ASSET ").rsplit(" ", 1) for line in lines if line.startswith("ASSET ")]
    require(len(entries) == len(expected) and dict(entries) == expected,
            "device assets differ from the fixed application, models, replay input or probes")


def compare(observed, reference):
    for key, rows in observed.items():
        expected = reference[key]
        # Phase timing and decoder diagnostics are not deterministic evidence.
        if key == "phase":
            expected = [row[:3] for row in expected]
        require(len(expected) == len(rows), f"{key} record count differs")
        for index, (fixed, result) in enumerate(zip(expected, rows)):
            require(fixed == result, f"{key} differs at record {index}")


def load_reference(reference_root):
    fixed = json.loads(pinned(reference_root / "comparison.json", REFERENCE_HASH))
    assets = json.loads(pinned(reference_root / "mikan-inputs.json", ASSETS_HASH))
    for script, expected in FIXTURES.items():
        pinned(reference_root / "fixtures" / script, expected)
    require(fixed.get("complete") is True and fixed["runs"]["B1"]["sha"] == REFERENCE_COMMIT,
            "reference is not the complete archived Mosaico comparison")

    return fixed, assets


def verify(run, reference_root, source, app_sha):
    fixed, assets = load_reference(reference_root)
    identity = check_identity(run, source, app_sha)
    check_assets(run, assets["sha256"])
    observed, measurements = decode_replay(run)
    compare(observed, fixed["references"]["B1"])
    return {
        "check": "F5",
        "status": "PASS",
        "sourceCommit": source,
        "appSha256": app_sha,
        "board": identity["board"],
        "deviceId": identity["deviceId"],
        "firmwareVersion": identity["firmwareVersion"],
        "referenceCommit": REFERENCE_COMMIT,
        "referenceSha256": REFERENCE_HASH,
        "applicationCommit": assets["appCommit"],
        "assetsManifestSha256": ASSETS_HASH,
        "records": {name: len(rows) for name, rows in observed.items()},
        "measurements": measurements,
    }


def record(args):
    """Collect a new run with the installed device CLI and pinned replay code."""
    _, assets = load_reference(args.reference_root)
    app = pinned(args.app, args.app_sha256)
    artifact_text = args.artifact.read_text()
    artifact = json.loads(artifact_text)
    require(artifact["sourceCommit"] == args.source_sha and artifact["appSha256"] == args.app_sha256
            and artifact.get("board") == "ESP32_S31_MOSAICO", "candidate app metadata does not match")
    require(0 < len(app) <= 7 * 1024 * 1024, "app does not fit the ordinary factory partition")

    args.run.mkdir()
    work = args.run.resolve()
    (work / "artifact.json").write_text(artifact_text)
    env = dict(os.environ, TMPDIR=str(work), TMP=str(work), TEMP=str(work))
    cli = ["node", str(args.device_cli.resolve())]

    def run(stem, *arguments):
        with (work / f"{stem}.json").open("x") as stdout, (work / f"{stem}.ndjson").open("x") as stderr:
            subprocess.run([*cli, arguments[0], "--port", args.port, "--role", "usb", *arguments[1:], "--json"],
                           stdout=stdout, stderr=stderr, env=env, timeout=175, check=True)

    def script(stem, path):
        run(stem, "python", "--file", str(path.resolve()), "--completion", "wait",
            "--timeout", "150000", "--max-output-chars", "500000")

    run("identity", "inspect", "--fields", "identity")
    envelope = json.loads((work / "identity.json").read_text())
    identity = envelope["result"]["identity"]
    require(envelope.get("ok") is True and identity.get("board") == "ESP32_S31_MOSAICO"
            and identity.get("firmwareVersion") == artifact["firmwareVersion"], "selected Mosaico firmware differs")
    fingerprint = work / "verify-app.py"
    fingerprint.write_text(f"""from esp32 import Partition
import hashlib
p = Partition(Partition.RUNNING)
assert p.info()[2] == 0x10000 and p.info()[4] == "factory"
b = bytearray(4096)
h = hashlib.sha256()
for i in range(({len(app)} + len(b) - 1)//len(b)):
    p.readblocks(i, b)
    h.update(memoryview(b)[:min(len(b), {len(app)} - i * len(b))])
print("APP_SHA", h.digest().hex())
del b, p, h
""")
    script("app", fingerprint)
    check_identity(work, args.source_sha, args.app_sha256)
    fixtures = args.reference_root / "fixtures"
    script("assets", fixtures / "verify-mikan.py")
    check_assets(work, assets["sha256"])
    for stem, filename in (("mikan", "mikan-replay.py"), ("layers", "mikan-layers.py"),
                           ("eye", "mikan-crop.py"), ("phase", "mikan-phase.py")):
        script(stem, fixtures / filename)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", type=Path, required=True, help="directory with candidate CLI receipts")
    parser.add_argument("--reference-root", type=Path, required=True, help="archived s31-ab directory")
    parser.add_argument("--source-sha", required=True)
    parser.add_argument("--app-sha256", required=True)

    parser.add_argument("--record", action="store_true", help="record a fresh run before verifying; uses the selected board")
    parser.add_argument("--device-cli", type=Path, help="installed ESP-Vision device CLI")
    parser.add_argument("--port", help="explicit Mosaico USB-OTG CDC endpoint")
    parser.add_argument("--artifact", type=Path, help="candidate firmware build identity JSON")
    parser.add_argument("--app", type=Path, help="candidate app BIN")
    args = parser.parse_args()
    if args.record and not all((args.device_cli, args.port, args.artifact, args.app)):
        parser.error("--record requires --device-cli, --port, --artifact and --app")
    try:
        if args.record:
            record(args)
        report = verify(args.run, args.reference_root, args.source_sha, args.app_sha256)
    except FileNotFoundError as error:
        parser.exit(2, f"F5 pending: required external asset or receipt missing: {error.filename}\n")
    except (ValueError, KeyError, TypeError, IndexError, subprocess.SubprocessError) as error:
        parser.exit(1, f"F5 failed: {error}\n")
    print(json.dumps(report, indent=2))


if __name__ == "__main__":
    main()
