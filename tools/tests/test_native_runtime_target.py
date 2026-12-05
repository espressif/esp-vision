# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
from hashlib import sha256
import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "ci/check_native_runtime_target.py"
SPEC = importlib.util.spec_from_file_location("check_native_runtime_target", SCRIPT)
CHECK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(CHECK)
ELF_SHA = "0123456789abcdef" * 4


def all_in_one_log():
    rows = [f"NATIVE_ALL_IN_ONE_BEGIN synthetic_rgb565=160x120 rounds=2 frames=3 elf_sha256={ELF_SHA}"]
    epoch = 0

    def start():
        nonlocal epoch
        epoch += 1
        rows.append(f"RUNTIME_STATE RUNNING epoch={epoch}")

    def stop():
        rows.append("RUNTIME_STATE IDLE")

    for round_number in (1, 2):
        for case in ("face", "pedestrian", "track", "sine", "person"):
            start()
            if case in ("face", "pedestrian", "track"):
                rows.append(f"MANUAL_PASS case={case} epoch={epoch}")
            stop()
            if case == "track":
                start()
                rows.append(f"TRACK_RESTART_PASS needs_init=1 epoch={epoch}")
                stop()
            rows.append(f"CASE_PASS round={round_number} case={case}")
    for first, last in (("face", "pedestrian"), ("sine", "person"), ("face", "sine")):
        start()
        for src, dst in ((first, last), (last, first), (first, last)):
            previous = epoch
            stop()
            start()
            rows.append(f"STALE_OFFER_PASS from={src} to={dst} epoch={previous}")
            rows.append(f"SWITCH_PASS from={src} to={dst} epoch={epoch}")
        stop()
        if first == "face" and last == "pedestrian":
            start()
            stop()
            rows.append("ROI_PIPELINE_PASS first=face second=pedestrian calls=2 fixed_roi=0.25,0.25,0.5,0.5")
    rows.append("RUNTIME_STATE CLOSED")
    rows.append("RUNTIME_CLOSED accepted=72 released=72")
    rows.append("ALL_IN_ONE_DONE status=PASS selected=5 skipped=0 image_switch=1 tensor_switch=1 "
                "backend_switch=1 roi_pipeline=1 hardware_camera=0")
    return "\n".join(rows) + "\n"


class AllInOneLogTests(unittest.TestCase):
    def test_expected_coverage(self):
        result = CHECK.verify_all_in_one(all_in_one_log(), ELF_SHA)
        self.assertEqual(result["case_pass"], 10)
        self.assertEqual(result["accepted"], result["released"])

    def test_wrong_identity(self):
        with self.assertRaisesRegex(ValueError, "NATIVE_ALL_IN_ONE_BEGIN"):
            CHECK.verify_all_in_one(all_in_one_log(), "a" * 64)

    def test_rejects_incomplete_or_duplicate_transcript(self):
        good = all_in_one_log()
        cases = {
            "missing case": good.replace("CASE_PASS round=1 case=face\n", ""),
            "duplicate case": good.replace("CASE_PASS round=1 case=face\n", "CASE_PASS round=1 case=face\n" * 2),
            "lost release": good.replace("released=72", "released=71"),
            "missing ROI": good.replace("ROI_PIPELINE_PASS", "INFO"),
            "duplicate finish": good + good.splitlines()[-1],
            "truncated": good[:-25],
            "reset": good.replace("RUNTIME_STATE CLOSED", "rst:0x7 (TG0WDT_SYS_RST)\nRUNTIME_STATE CLOSED"),
            "partial": good.replace("status=PASS", "status=PARTIAL"),
            "second run": good + good,
        }
        for name, transcript in cases.items():
            with self.subTest(name=name), self.assertRaises(ValueError):
                CHECK.verify_all_in_one(transcript, ELF_SHA)

    def test_stale_offer_groups_and_order(self):
        good = all_in_one_log()
        bad = good.replace("STALE_OFFER_PASS from=sine to=person", "STALE_OFFER_PASS from=face to=person", 1)
        with self.assertRaisesRegex(ValueError, "switch or stale-offer"):
            CHECK.verify_all_in_one(bad, ELF_SHA)


    def test_rejects_replayed_or_misordered_switch_epoch(self):
        good = all_in_one_log()
        replay = good.replace("STALE_OFFER_PASS from=face to=pedestrian epoch=15\n"
                              "SWITCH_PASS from=face to=pedestrian epoch=16",
                              "STALE_OFFER_PASS from=face to=pedestrian epoch=13\n"
                              "SWITCH_PASS from=face to=pedestrian epoch=14")
        missing_idle = good.replace("RUNTIME_STATE IDLE\n", "", 1)
        wrong_running = good.replace("RUNTIME_STATE RUNNING epoch=14", "RUNTIME_STATE RUNNING epoch=13")
        after_idle = good.replace("STALE_OFFER_PASS from=face to=pedestrian epoch=13\n"
                                  "SWITCH_PASS from=face to=pedestrian epoch=14\nRUNTIME_STATE IDLE",
                                  "RUNTIME_STATE IDLE\nSTALE_OFFER_PASS from=face to=pedestrian epoch=13\n"
                                  "SWITCH_PASS from=face to=pedestrian epoch=14")
        for broken in (replay, missing_idle, wrong_running, after_idle):
            self.assertNotEqual(good, broken)
            with self.assertRaises(ValueError):
                CHECK.verify_all_in_one(broken, ELF_SHA)


def runtime_target_log():
    rows = [f"NATIVE_RUNTIME_TARGET_BEGIN elf_sha256={ELF_SHA}"]
    rows.extend(f"RUNTIME_QUEUE_PASS round={r} accepted=6 released=6 cancel_request=1 stop_cancelled=2 reentry=1 "
                "stop_us=40400 heap_before=185313 heap_after=185313" for r in range(1, 11))
    rows.extend(f"RUNTIME_SINE_PASS round={r} input={raw} output={output} accepted=1 released=1"
                for r, raw, output in ((1, -128, 4), (2, -64, 127), (3, 64, -128)))
    rows.append("NATIVE_RUNTIME_TARGET_DONE status=PASS queue_rounds=10 sine_rounds=3")
    return "\n".join(rows) + "\n"


class RuntimeTargetLogTests(unittest.TestCase):
    def test_expected_rounds_and_ownership(self):
        result = CHECK.verify_runtime_target(runtime_target_log(), ELF_SHA)
        self.assertEqual(len(result["queue_lifecycle"]), 10)
        self.assertEqual(result["sine_rounds"], 3)
        self.assertEqual(result["explicit_cancel"], 10)
        self.assertEqual(result["stop_cancelled"], 20)
        self.assertEqual(result["accepted"], result["released"])

    def test_rejects_wrong_output_duplicate_round_and_lost_release(self):
        good = runtime_target_log()
        for original, replacement in (("output=127", "output=126"), ("round=10", "round=9"),
                                      ("released=6", "released=5"), ("cancel_request=1", "cancel_request=0"),
                                      ("stop_cancelled=2", "stop_cancelled=1"), ("reentry=1", "reentry=0")):
            with self.subTest(original=original), self.assertRaises(ValueError):
                CHECK.verify_runtime_target(good.replace(original, replacement, 1), ELF_SHA)


class PhysicalEvidenceTests(unittest.TestCase):
    def setUp(self):
        configured = os.environ.get("ESP_VISION_WORK_DIR") or os.environ.get("TMPDIR")
        base = Path(configured) if configured else SCRIPT.parents[2].parent / ".esp-vision" / "native-runtime-host"
        base.mkdir(parents=True, exist_ok=True)
        temp = tempfile.TemporaryDirectory(dir=base, prefix="target-receipt-")
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.identity = {
            "schemaVersion": 1, "ok": True, "command": "inspect",
            "result": {"identity": {"deviceId": "e8f60ae75642", "board": "ESP32_P4X_EYE"}},
        }
        self.outcome = {
            "board_id": "e8f60ae75642", "app_sha256": "a" * 64, "app_bytes": 512,
            "elf_sha256": ELF_SHA, "source_sha": "b" * 40, "profile": "all-in-one",
            "target": "esp32p4", "sdkconfig_sha256": "c" * 64, "log_sha256": "d" * 64,
            "archive_sha256": {"esp_vision_libs": "1" * 64, "esp_vision_runtime": "2" * 64},
        }
        self.console = {"kind": "USB Serial/JTAG", "endpoint": "/dev/serial/by-path/test",
                        "interface_id": "mock-physical-path|E8:F6:0A:E7:56:42"}
        self.interface = (
            b"SUBSYSTEM=tty\nDEVNAME=/dev/ttyACM5\nID_PATH=mock-physical-path\n"
            b"ID_VENDOR_ID=303a\nID_MODEL_ID=1001\nID_SERIAL_SHORT=E8:F6:0A:E7:56:42\n"
        )
        self.flash = b"synthetic flash byte verification log"
        self.prep = {key: value for key, value in self.outcome.items() if key != "log_sha256"}
        self.prep.update(schema_version=1, status="PASS", board="ESP32_P4X_EYE",
                         partition=[0, 0, 0x10000, 0x700000, "factory", False],
                         running_partition_sha256="e" * 64)
        self.operator = {"schema_version": 1, "operator": "tester", "board_id": "e8f60ae75642",
                         "verified_app_sha256": self.outcome["app_sha256"],
                         "flash_verification": "esptool-verify-flash", "log_sha256": self.outcome["log_sha256"]}

    def write_records(self):
        def data(name, content):
            data_file = self.root / name
            data_file.write_bytes(content)
            return data_file, sha256(content).hexdigest()

        def record(name, content):
            return data(name, json.dumps(content).encode())

        identity, identity_hash = record("identity.json", self.identity)
        interface, interface_hash = data("interface.txt", self.interface)
        flash, flash_hash = data("flash.log", self.flash)
        self.console["interface_receipt_sha256"] = interface_hash
        self.prep.update(identity_receipt_sha256=identity_hash, console=self.console)
        prep, prep_hash = record("prep.json", self.prep)
        self.operator.update(preparation_receipt_sha256=prep_hash, console=self.console,
                             flash_verification_log_sha256=flash_hash, capture_interface_sha256=interface_hash)
        operator, _ = record("operator.json", self.operator)
        return identity, prep, operator, interface, flash

    def test_binds_inspected_board_and_exact_interface(self):
        result = CHECK.verify_physical(self.outcome, *self.write_records())
        self.assertEqual(result["board"], "ESP32_P4X_EYE")
        self.assertEqual(result["console"]["interface_id"], "mock-physical-path|E8:F6:0A:E7:56:42")

    def test_different_boards_and_artifacts_fail(self):
        with self.assertRaisesRegex(ValueError, "inspected physical board"):
            CHECK.verify_physical(dict(self.outcome, board_id="other-board"), *self.write_records())
        self.prep["app_sha256"] = "f" * 64
        with self.assertRaisesRegex(ValueError, "tested artifact differ at app_sha256"):
            CHECK.verify_physical(self.outcome, *self.write_records())

    def test_fails_for_redirection_or_stale_log(self):
        identity, prep, operator, interface, flash = self.write_records()
        tampered = json.loads(operator.read_text())
        tampered["console"]["endpoint"] = "/dev/serial/by-path/alternate"
        operator.write_text(json.dumps(tampered))
        with self.assertRaisesRegex(ValueError, "recorded console differs"):
            CHECK.verify_physical(self.outcome, identity, prep, operator, interface, flash)
        with self.assertRaisesRegex(ValueError, "another console transcript"):
            CHECK.verify_physical(dict(self.outcome, log_sha256="f" * 64), *self.write_records())

    def test_fails_for_another_p4_with_the_same_console_kind(self):
        self.interface = self.interface.replace(b"56:42", b"56:53")
        with self.assertRaisesRegex(ValueError, "belongs to another board"):
            CHECK.verify_physical(self.outcome, *self.write_records())

    def test_fails_for_another_interface_or_unverified_flash(self):
        identity, prep, operator, interface, flash = self.write_records()
        interface.write_bytes(self.interface.replace(b"mock-physical-path", b"other-cable"))
        with self.assertRaisesRegex(ValueError, "enumeration differs"):
            CHECK.verify_physical(self.outcome, identity, prep, operator, interface, flash)
        identity, prep, operator, interface, flash = self.write_records()
        flash.write_bytes(b"another verification")
        with self.assertRaisesRegex(ValueError, "another flash verification transcript"):
            CHECK.verify_physical(self.outcome, identity, prep, operator, interface, flash)
