# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check sample validation and equivalence for board PIE acceptance."""

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
from compare_board_pie import (RISCV, RISCV_FLAGS, S3, S3_FLAGS, compare, read_report, read_sdkconfig,
                               verify_build_pair)


def report(version, cost, board="ESP32_S31_MOSAICO"):
    return {
        "check": "board_pie_probe",
        "status": "PASS",
        "data": {
            "identity": {"board": board, "deviceId": "same-board", "firmwareVersion": version},
            "cpuHz": 360_000_000,
            "samples": [
                {"op": op, "width": width, "height": 48, "microseconds": [cost] * 30, "sha256": "a" * 64}
                for op in sorted(S3 if board in ("ESP32_S3_EYE", "ESP32_S3_DEVKITC_UVC") else RISCV) for width in (159, 160)
            ],
        },
    }


class CompareBoardPieTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.files = [Path(self.tmp.name) / f"{i}.jsonl" for i in range(4)]

    def write(self, records):
        summary = dict(check="summary", passed=1, failed=0, skipped=0, blocked=0)
        for path, record in zip(self.files, records):
            path.write_text(json.dumps(record) + "\n" + json.dumps(summary) + "\n")
        return tuple(map(read_report, self.files))

    def compare(self, *records):
        return compare(self.write(records), improvement=0.05, p95_limit=0.05, noise_limit=0.05)

    def test_same_board_complete_and_equivalent(self):
        checked = self.compare(report("a", 100), report("b", 90), report("b", 90), report("a", 100))
        self.assertEqual(len(checked["cases"]), len(RISCV) * 2)
        self.assertTrue(all(case["status"] == "pass" for case in checked["cases"]))

    def test_clock_and_output_changes_rejected(self):
        a, b1, b2 = report("a", 100), report("b", 90), report("b", 90)
        b1["data"]["cpuHz"] += 1
        with self.assertRaisesRegex(ValueError, "same physical board and clock"):
            self.compare(a, b1, b2, a)
        b1["data"]["cpuHz"] -= 1
        b1["data"]["samples"][0]["sha256"] = "b" * 64
        with self.assertRaisesRegex(ValueError, "Pixel mismatch"):
            self.compare(a, b1, b2, a)

    def test_noisy_baseline_or_regression_is_not_a_pass(self):
        noisy = self.compare(report("a", 100), report("b", 90), report("b", 90), report("a", 120))
        self.assertTrue(all(case["status"] == "retest" for case in noisy["cases"]))
        regressed = self.compare(report("a", 100), report("b", 110), report("b", 110), report("a", 100))
        self.assertTrue(all(case["status"] == "review" for case in regressed["cases"]))

    def make_build(self, name, enabled, source_commit="a" * 40, board="ESP32_S31_MOSAICO"):
        root = Path(self.tmp.name) / name
        root.mkdir()
        image = name.encode()
        (root / "app.bin").write_bytes(image)
        (root / "partition.bin").write_bytes(b"factory at 0x10000")
        (root / "boot.bin").write_bytes(b"bootloader")
        (root / "flasher_args.json").write_text(json.dumps({
            "app": {"file": "app.bin", "offset": "0x10000"},
            "partition-table": {"file": "partition.bin"},
            "bootloader": {"file": "boot.bin"},
        }))
        (root / "release-build-identity.json").write_text(json.dumps({
            "schemaVersion": 1, "board": board, "firmwareVersion": name,
            "sourceCommit": source_commit, "appSha256": hashlib.sha256(image).hexdigest(),
        }))
        config = ["CONFIG_FIXED=y"]
        for flag in sorted(S3_FLAGS if board in ("ESP32_S3_EYE", "ESP32_S3_DEVKITC_UVC") else RISCV_FLAGS):
            key = f"CONFIG_ESP_VISION_LIBS_{flag}"
            config.append(f"{key}=y" if enabled else f"# {key} is not set")
        (root / "sdkconfig").write_text("\n".join(config) + "\n")
        return root

    def test_build_pair_matches_logs_and_only_changes_the_planned_flags(self):
        a, b = self.make_build("a", False), self.make_build("b", True)
        benchmark = dict(board="ESP32_S31_MOSAICO", versions=["a", "b", "b", "a"])
        proof = verify_build_pair(a, b, benchmark)
        self.assertEqual(proof["candidate"]["app_offset"], 0x10000)
        self.assertEqual(len(proof["enabled_options"]), 4)
        (b / "sdkconfig").write_text((b / "sdkconfig").read_text().replace("CONFIG_FIXED=y", "CONFIG_FIXED=0"))
        with self.assertRaisesRegex(ValueError, "extra .*CONFIG_FIXED"):
            verify_build_pair(a, b, benchmark)

    def test_s3_requires_both_inversion_formats(self):
        board = "ESP32_S3_EYE"
        a, b = report("a", 100, board), report("b", 90, board)
        self.assertEqual(len(self.compare(a, b, b, a)["cases"]), 22)
        for op in ("s3_gray_invert", "s3_rgb_invert"):
            partial = report("b", 90, board)
            samples = partial["data"]["samples"]
            partial["data"]["samples"] = [row for row in samples if row["op"] != op]
            with self.assertRaisesRegex(ValueError, "incomplete operation matrix"):
                self.compare(a, partial, b, a)

    def test_devkitc_uvc_uses_s3_matrix_and_options(self):
        board = "ESP32_S3_DEVKITC_UVC"
        a, b = report("a", 100, board), report("b", 90, board)
        result = self.compare(a, b, b, a)
        self.assertEqual(len(result["cases"]), 22)
        proof = verify_build_pair(self.make_build("a", False, board=board),
                                  self.make_build("b", True, board=board), result)
        self.assertEqual(set(proof["enabled_options"]), {"CONFIG_ESP_VISION_LIBS_" + k for k in S3_FLAGS})

    def test_s3_requires_inversion_option(self):
        board = "ESP32_S3_EYE"
        a, b = self.make_build("a", False, board=board), self.make_build("b", True, board=board)
        benchmark = dict(board=board, versions=["a", "b", "b", "a"])
        proof = verify_build_pair(a, b, benchmark)
        key = "CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE"
        self.assertIn(key, proof["enabled_options"])
        config = b / "sdkconfig"
        config.write_text(config.read_text().replace(f"{key}=y", f"# {key} is not set"))
        with self.assertRaisesRegex(ValueError, "Missing .*S3_INVERT_PIE"):
            verify_build_pair(a, b, benchmark)

    def test_build_pair_rejects_different_source_commits(self):
        baseline = self.make_build("a", False)
        candidate = self.make_build("b", True, source_commit="b" * 40)
        benchmark = dict(board="ESP32_S31_MOSAICO", versions=["a", "b", "b", "a"])
        with self.assertRaisesRegex(ValueError, "same source commit"):
            verify_build_pair(baseline, candidate, benchmark)

    def test_sdkconfig_accepts_duplicate_legacy_aliases_with_equal_values(self):
        path = Path(self.tmp.name) / "sdkconfig"
        alias = "CONFIG_ESP32_WIFI_STATIC_RX_BUFFER_NUM"
        path.write_text(f"{alias}=10\n{alias}=10\n")
        self.assertEqual(read_sdkconfig(path), {alias: "10"})
        path.write_text(f"{alias}=10\n{alias}=8\n")
        with self.assertRaisesRegex(ValueError, "conflicting values"):
            read_sdkconfig(path)

    def test_altered_app_partition_and_version_cannot_pass(self):
        a, b = self.make_build("a", False), self.make_build("b", True)
        benchmark = dict(board="ESP32_S31_MOSAICO", versions=["a", "b", "b", "a"])
        (b / "partition.bin").write_bytes(b"changed partition")
        with self.assertRaisesRegex(ValueError, "partition bytes"):
            verify_build_pair(a, b, benchmark)
        (b / "app.bin").write_bytes(b"changed image")
        with self.assertRaisesRegex(ValueError, "app SHA-256"):
            verify_build_pair(a, b, benchmark)
        benchmark["versions"][1] = "unrelated-firmware"
        with self.assertRaisesRegex(ValueError, "build identity"):
            verify_build_pair(a, b, benchmark)

    def test_partial_matrix_cannot_pass(self):
        bad = report("b", 90)
        bad["data"]["samples"].pop()
        with self.assertRaisesRegex(ValueError, "incomplete operation matrix"):
            self.write([report("a", 100), bad, report("b", 90), report("a", 100)])
