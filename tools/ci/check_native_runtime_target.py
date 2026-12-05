#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Validate a native Runtime target log against the installed build artifacts."""

import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
import re
import runpy
from xml.etree import ElementTree as ET


MODELS = ("face", "pedestrian", "track", "sine", "person")
SWITCH_PAIRS = (("face", "pedestrian"), ("sine", "person"), ("face", "sine"))
HEX_SHA256 = re.compile(r"[0-9a-f]{64}")
# Chip header ID, physical board and the console used by the target images.
TARGETS = {
    "esp32p4": (18, "ESP32_P4X_EYE", "USB Serial/JTAG"),
    "esp32s3": (9, "ESP32_S3_EYE", "UART0"),
    "esp32s31": (32, "ESP32_S31_MOSAICO", "UART0"),
}
SINE = "tflite/sine/sine.tflite"
SINE_SHA256 = "b8ba5f16b2427f043058c4ee9d22558dc31a7f162a0e2f053712118088d524dc"
FIVE_MODEL_ASSETS = {
    "espdet/pico/face/espdet_pico_224_224_face.espdl", "pedestrian_detect/pedestrian_detect_pico.espdl",
    "nanotrack_v2/template_deploy.espdl", "nanotrack_v2/search_deploy.espdl", "nanotrack_v2/head_deploy.espdl",
    SINE, "tflite/person_detect/person_detect.tflite",
}


def check(condition, message):
    if not condition:
        raise ValueError(message)


def one(lines, prefix, expected):
    found = [line for line in lines if line.startswith(prefix)]
    check(len(found) == 1 and re.fullmatch(expected, found[0]),
          f"Expected one matching {prefix.strip()} record, found {found}")
    return found[0]


def session_lines(log, begin, begin_pattern, done, end_pattern):
    lines = log.splitlines()
    start = one(lines, begin, begin_pattern)
    end = one(lines, done, end_pattern)
    check(lines.index(start) < lines.index(end), "Completion precedes run start")
    run = lines[lines.index(start):lines.index(end) + 1]
    check(not any(re.search(
        r"Guru Meditation|Panic handler|assert failed|Watchdog got triggered|"
        r"abort\(\) was called|^rst:|^ESP-ROM:|^FAIL\s|^STAGE_ERROR|^SKIP\s", line
    ) for line in run), "Run contains a failure, skip or unexpected reset")
    return run


def verify_all_in_one(log, elf_sha):
    run = session_lines(
        log, "NATIVE_ALL_IN_ONE_BEGIN",
        rf"NATIVE_ALL_IN_ONE_BEGIN synthetic_rgb565=160x120 rounds=2 frames=3 elf_sha256={elf_sha}",
        "ALL_IN_ONE_DONE",
        r"ALL_IN_ONE_DONE status=PASS selected=5 skipped=0 image_switch=1 tensor_switch=1 "
        r"backend_switch=1 roi_pipeline=1 hardware_camera=0",
    )
    cases = [line for line in run if line.startswith("CASE_PASS")]
    check(Counter(cases) == Counter(f"CASE_PASS round={r} case={c}" for r in (1, 2) for c in MODELS),
          "Wrong model/round coverage or duplicate case result")

    def records(marker, pattern):
        result = []
        for position, line in enumerate(run):
            if line.startswith(marker):
                match = re.fullmatch(pattern, line)
                check(match, f"Invalid {marker} record")
                result.append((position, *match.groups()))
        return result

    states = [(position, line) for position, line in enumerate(run) if line.startswith("RUNTIME_STATE")]
    check(len(states) == 51 and states[-1][1] == "RUNTIME_STATE CLOSED", "Expected 25 complete running epochs and close")
    phases = {}
    epochs = []
    for (start, opened), (stop, closed) in zip(states[0::2], states[1::2]):
        match = re.fullmatch(r"RUNTIME_STATE RUNNING epoch=([1-9]\d*)", opened)
        check(match and closed == "RUNTIME_STATE IDLE", "Each running epoch must end with IDLE")
        epoch = int(match[1])
        check(not epochs or epoch > epochs[-1], "Running epochs must advance monotonically")
        phases[epoch] = (start, stop)
        epochs.append(epoch)
    next_epoch = dict(zip(epochs, epochs[1:]))

    def in_phase(position, epoch):
        bounds = phases.get(int(epoch))
        return bounds and bounds[0] < position < bounds[1]

    manual = records("MANUAL_PASS", r"MANUAL_PASS case=(\w+) epoch=([1-9]\d*)")
    check(Counter(case for _, case, _ in manual) == Counter(face=2, pedestrian=2, track=2)
          and len({epoch for _, _, epoch in manual}) == 6
          and all(in_phase(loc, epoch) for loc, _, epoch in manual), "Wrong manual offer coverage")
    tracks = records("TRACK_RESTART_PASS", r"TRACK_RESTART_PASS needs_init=1 epoch=([1-9]\d*)")
    check(len({epoch for _, epoch in tracks}) == len(tracks) == 2
          and all(in_phase(loc, epoch) for loc, epoch in tracks), "Expected two distinct track restarts")
    switches = records("SWITCH_PASS", r"SWITCH_PASS from=(\w+) to=(\w+) epoch=([1-9]\d*)")
    stale = records("STALE_OFFER_PASS", r"STALE_OFFER_PASS from=(\w+) to=(\w+) epoch=([1-9]\d*)")
    expected = [pair for first, last in SWITCH_PAIRS for pair in ((first, last), (last, first), (first, last))]
    check([row[1:3] for row in switches] == [row[1:3] for row in stale] == expected,
          "Wrong switch or stale-offer coverage")
    latest = 0
    for (switch_loc, _, _, current), (stale_loc, _, _, previous) in zip(switches, stale):
        check(int(previous) >= latest and next_epoch.get(int(previous)) == int(current),
              "Switch must advance from the immediately preceding running epoch")
        check(stale_loc < switch_loc and in_phase(stale_loc, current) and in_phase(switch_loc, current),
              "Stale offer and switch must occur in order in the new running epoch")
        latest = int(current)
    one(run, "ROI_PIPELINE_PASS", r"ROI_PIPELINE_PASS first=face second=pedestrian calls=2 fixed_roi=0\.25,0\.25,0\.5,0\.5")
    one(run, "RUNTIME_STATE CLOSED", r"RUNTIME_STATE CLOSED")
    one(run, "RUNTIME_CLOSED", r"RUNTIME_CLOSED accepted=72 released=72")
    return {"case_pass": 10, "manual_pass": 6, "switch_pass": 9, "stale_offer_pass": 9,
            "accepted": 72, "released": 72}



def verify_runtime_target(log, elf_sha):
    run = session_lines(
        log, "NATIVE_RUNTIME_TARGET_BEGIN", rf"NATIVE_RUNTIME_TARGET_BEGIN elf_sha256={elf_sha}",
        "NATIVE_RUNTIME_TARGET_DONE", r"NATIVE_RUNTIME_TARGET_DONE status=PASS queue_rounds=10 sine_rounds=3",
    )
    rounds = []
    for line in run:
        if not line.startswith("RUNTIME_QUEUE_PASS"):
            continue
        match = re.fullmatch(
            r"RUNTIME_QUEUE_PASS round=(\d+) accepted=6 released=6 cancel_request=1 stop_cancelled=2 reentry=1 "
            r"stop_us=([1-9]\d*) heap_before=([1-9]\d*) heap_after=([1-9]\d*)", line,
        )
        check(match, f"Invalid queue lifecycle result: {line}")
        index, stop_us, heap_before, heap_after = map(int, match.groups())
        rounds.append({"round": index, "stop_us": stop_us, "heap_before": heap_before, "heap_after": heap_after})
    check([item["round"] for item in rounds] == list(range(1, 11)), "Expected ten unique queue lifecycle rounds")
    sine = [line for line in run if line.startswith("RUNTIME_SINE_PASS")]
    check(sine == [
        f"RUNTIME_SINE_PASS round={round_no} input={raw} output={output} accepted=1 released=1"
        for round_no, raw, output in ((1, -128, 4), (2, -64, 127), (3, 64, -128))
    ], "Wrong sine output, input ownership or round count")
    return {"queue_lifecycle": rounds, "sine_rounds": len(sine), "explicit_cancel": 10, "stop_cancelled": 20, "accepted": 63, "released": 63}


def verify_artifact(receipt, app, source_sha, profile, target):
    check(re.fullmatch(r"[0-9a-f]{40}|[0-9a-f]{64}", source_sha), "Source must be a complete lowercase Git SHA")
    check(receipt["source_sha"] == source_sha and receipt["profile"] == profile
          and receipt["target"] == target, "Build receipt has the wrong source, profile or target")
    check(app.suffix == ".bin", "Expected the app binary")
    artifact_sha = receipt["artifacts"][app.name]
    image = app.read_bytes()
    check(sha256(image).hexdigest() == artifact_sha, "App SHA-256 mismatch")
    elf_sha = receipt["artifacts"][app.with_suffix(".elf").name]
    check(HEX_SHA256.fullmatch(elf_sha), "Invalid ELF SHA-256 in receipt")
    inspect_application = runpy.run_path(str(Path(__file__).resolve().parent / "irisfw/format.py"))["inspect_application"]
    descriptor = inspect_application(image, TARGETS[target][0])
    check(descriptor["elf_sha256"] == elf_sha, "App descriptor and install receipt ELF SHA-256 differ")
    project = "vision_runtime_all_in_one" if profile == "all-in-one" else "vision_runtime_target"
    check(descriptor["project"] == project, "App descriptor does not match the selected test profile")
    installed = receipt["installed"]
    check(set(installed) == {"esp_vision_libs", "esp_vision_runtime"}
          and all(HEX_SHA256.fullmatch(data["archive_sha256"]) for data in installed.values()),
          "Expected both installed archive fingerprints")
    return {"app_sha256": artifact_sha, "app_bytes": len(image), "elf_sha256": elf_sha,
            "archive_sha256": {name: data["archive_sha256"] for name, data in installed.items()}}



def read_record(path):
    data = path.read_bytes()
    return json.loads(data), sha256(data).hexdigest()



def tty_identity(raw, kind, board_id):
    properties = dict(line.split("=", 1) for line in raw.decode().splitlines() if "=" in line)
    check(properties.get("SUBSYSTEM") == "tty", "Console interface receipt must describe a tty")
    path = properties.get("ID_PATH") or properties.get("ID_SERIAL")
    serial = properties.get("ID_SERIAL_SHORT", "")
    check(path, "The selected tty has no stable device identifier")
    if kind == "USB Serial/JTAG":
        check((properties.get("ID_VENDOR_ID"), properties.get("ID_MODEL_ID")) == ("303a", "1001"),
              "The selected P4 interface is not USB Serial/JTAG")
        check(re.sub(r"[:-]", "", serial).lower() == board_id.lower(), "USB Serial/JTAG belongs to another board")
    return "|".join(part for part in (path, serial) if part), properties["DEVNAME"]

def verify_physical(outcome, identity_path, prep_path, operator_path, interface_path, flash_log_path):
    identity, identity_hash = read_record(identity_path)
    prep, prep_hash = read_record(prep_path)
    operator, operator_hash = read_record(operator_path)
    _, expected_board, expected_console = TARGETS[outcome["target"]]

    check(identity["schemaVersion"] == 1 and identity["command"] == "inspect" and identity["ok"] is True,
          "A successful ESP-VISION identity inspection is required")
    device = identity["result"]["identity"]
    check(device["deviceId"] == outcome["board_id"] and device["board"] == expected_board,
          "The inspected physical board differs from the requested board")
    check(prep["schema_version"] == 1 and prep["status"] == "PASS" and prep["board"] == expected_board,
          "A passing board preparation record is required")
    check(prep["identity_receipt_sha256"] == identity_hash, "Preparation is for a different identity receipt")
    for key in ("board_id", "source_sha", "profile", "target", "app_sha256", "app_bytes",
                "elf_sha256", "archive_sha256", "sdkconfig_sha256"):
        check(prep[key] == outcome[key], f"Preparation and tested artifact differ at {key}")
    partition = prep["partition"]
    check(isinstance(partition, list) and len(partition) == 6
          and partition[:3] == [0, 0, 0x10000] and partition[4:] == ["factory", False]
          and isinstance(partition[3], int) and partition[3] >= outcome["app_bytes"]
          and HEX_SHA256.fullmatch(prep["running_partition_sha256"]),
          "The prepared factory partition cannot accept this app")
    console = prep["console"]
    check(console["kind"] == expected_console, "The tested console does not match the board profile")
    check(all(isinstance(console[key], str) and console[key].strip() for key in ("endpoint", "interface_id"))
          and Path(console["endpoint"]).is_absolute() and HEX_SHA256.fullmatch(console["interface_receipt_sha256"]),
          "Preparation requires a specific console endpoint and interface identifier")

    check(operator["schema_version"] == 1 and operator["board_id"] == device["deviceId"]
          and isinstance(operator["operator"], str) and operator["operator"].strip(),
          "The operator must describe the inspected board")
    interface = interface_path.read_bytes()
    check(sha256(interface).hexdigest() == operator["capture_interface_sha256"],
          "The interface enumeration differs from the operator's capture record")
    check(tty_identity(interface, expected_console, device["deviceId"])[0] == console["interface_id"],
          "The capture interface differs from the prepared tty")
    check(operator["preparation_receipt_sha256"] == prep_hash, "The operator used another preparation record")
    check(operator["console"] == console, "The recorded console differs from the prepared interface")
    check(operator["verified_app_sha256"] == outcome["app_sha256"]
          and operator["flash_verification"] in ("esptool-verify-flash", "readback-sha256")
          and HEX_SHA256.fullmatch(operator["flash_verification_log_sha256"]),
          "The operator must record app-only flash verification for the tested artifact")
    flash_log = flash_log_path.read_bytes()
    check(flash_log and sha256(flash_log).hexdigest() == operator["flash_verification_log_sha256"],
          "The operator recorded another flash verification transcript")
    check(operator["log_sha256"] == outcome["log_sha256"], "The operator recorded another console transcript")
    return {"board": expected_board, "console": console, "operator": operator["operator"],
            "identity_receipt_sha256": identity_hash, "preparation_receipt_sha256": prep_hash,
            "operator_receipt_sha256": operator_hash,
            "capture_interface_sha256": operator["capture_interface_sha256"],
            "flash_verification_log_sha256": operator["flash_verification_log_sha256"]}

def write_junit(path, name, failure):
    suite = ET.Element("testsuite", name="native_runtime_target", tests="1",
                       failures="1" if failure else "0")
    case = ET.SubElement(suite, "testcase", classname="native_runtime_target", name=name)
    if failure:
        ET.SubElement(case, "failure", message=failure)
    ET.ElementTree(suite).write(path, encoding="utf-8", xml_declaration=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-sha", required=True)
    parser.add_argument("--profile", choices=("all-in-one", "runtime-target"), required=True)
    parser.add_argument("--target", choices=("esp32p4", "esp32s3", "esp32s31"), required=True)
    parser.add_argument("--install-receipt", type=Path, required=True)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--board-id", required=True, help="Inspected board device ID or diagnostic runner label")
    parser.add_argument("--evidence", choices=("diagnostic", "physical"), default="diagnostic")
    parser.add_argument("--identity-receipt", type=Path, help="Raw board identity output taken at preparation")
    parser.add_argument("--preparation-receipt", type=Path, help="Matching native board preparation JSON")
    parser.add_argument("--operator-receipt", type=Path, help="Operator's record connecting verification and console")
    parser.add_argument("--interface-receipt", type=Path, help="Raw enumeration of the tty used to capture the console")
    parser.add_argument("--flash-verification-log", type=Path, help="Raw log of app-only flash byte verification")
    parser.add_argument("--log", type=Path, required=True, help="Console log captured for one run")
    parser.add_argument("--receipt", type=Path, required=True)
    parser.add_argument("--junit", type=Path, required=True)
    args = parser.parse_args()
    if args.profile == "all-in-one" and args.target != "esp32p4":
        parser.error("The five-model profile is for esp32p4")
    evidence_paths = (args.identity_receipt, args.preparation_receipt, args.operator_receipt,
                      args.interface_receipt, args.flash_verification_log)
    if args.evidence == "physical" and not all(evidence_paths):
        parser.error("Physical evidence requires identity, preparation, operator, interface and flash verification files")
    if args.evidence == "diagnostic" and any(evidence_paths):
        parser.error("Board receipts require --evidence physical")
    failure = None
    outcome = {"board_id": args.board_id, "source_sha": args.source_sha, "profile": args.profile,
               "target": args.target, "evidence": args.evidence}
    try:
        install = json.loads(args.install_receipt.read_text(encoding="utf-8"))
        artifact = verify_artifact(install, args.app, args.source_sha, args.profile, args.target)
        models = install["models"]
        expected_models = FIVE_MODEL_ASSETS if args.profile == "all-in-one" else {SINE}
        check(isinstance(models, dict) and set(models) == expected_models and models[SINE] == SINE_SHA256
              and all(HEX_SHA256.fullmatch(digest) for digest in models.values()), "Unexpected model asset fingerprints")
        log = args.log.read_bytes()
        outcome.update(artifact, models=models, log_sha256=sha256(log).hexdigest(), sdk=install["sdk"],
                       sdkconfig_sha256=install["sdkconfig_sha256"], lock_sha256=install["lock_sha256"])
        verify = verify_all_in_one if args.profile == "all-in-one" else verify_runtime_target
        outcome.update(verify(log.decode(errors="replace"), artifact["elf_sha256"]))
        if args.evidence == "physical":
            outcome.update(verify_physical(outcome, *evidence_paths))
    except (OSError, KeyError, TypeError, ValueError) as exc:
        failure = str(exc)
        outcome["failure"] = failure
    outcome["status"] = "FAIL" if failure else "PASS"
    outcome["physical_qualification"] = failure is None and args.evidence == "physical"
    args.receipt.write_text(json.dumps(outcome, indent=2) + "\n", encoding="utf-8")
    write_junit(args.junit, f"{args.profile}/{args.target}", failure)
    if failure:
        parser.exit(1, f"{failure}\n")


if __name__ == "__main__":
    main()
