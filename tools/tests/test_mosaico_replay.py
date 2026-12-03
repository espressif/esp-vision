# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

import hashlib
import json
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "ci"))
import verify_mosaico_replay as replay


class MosaicoReplayTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.path = Path(self.directory.name)

    def log(self, stem, text, truncated=False):
        (self.path / f"{stem}.json").write_text(json.dumps({
            "ok": True, "result": {"ok": True, "outputTruncated": truncated},
        }))
        (self.path / f"{stem}.ndjson").write_text(json.dumps({
            "event": "python.output", "data": text,
        }) + "\n")

    def test_wrong_or_duplicate_asset_fingerprint_fails(self):
        self.log("assets", "ASSET /flash/test.py 123\nMIKAN_INPUTS_PASS\n")
        replay.check_assets(self.path, {"/flash/test.py": "123"})
        with self.assertRaisesRegex(ValueError, "assets differ"):
            replay.check_assets(self.path, {"/flash/test.py": "456"})
        self.log("assets", "ASSET /flash/test.py 123\nASSET /flash/test.py 123\nMIKAN_INPUTS_PASS\n")
        with self.assertRaisesRegex(ValueError, "assets differ"):
            replay.check_assets(self.path, {"/flash/test.py": "123"})

    def test_truncated_output_and_duplicate_completion_fail(self):
        self.log("eye", "EYE_ROI_PASS 72\nEYE_ROI_PASS 72\n")
        with self.assertRaisesRegex(ValueError, "repeated completion"):
            replay.completed(replay.output(self.path, "eye"), "EYE_ROI_PASS 72")
        self.log("eye", "EYE_ROI_PASS 72\n", truncated=True)
        with self.assertRaisesRegex(ValueError, "intact output"):
            replay.output(self.path, "eye")

    def test_semantic_parity_ignores_tensor_timing_only(self):
        output = {"phase": [["A", "input", "output"]], "eyes": ["EYE_HASH 1 fixed"]}
        reference = {"phase": [["A", "input", "output", 1000]], "eyes": ["EYE_HASH 1 fixed"]}
        replay.compare(output, reference)
        with self.assertRaisesRegex(ValueError, "phase differs at record 0"):
            replay.compare({**output, "phase": [["A", "input", "changed"]]}, reference)
        with self.assertRaisesRegex(ValueError, "eyes differs at record 0"):
            replay.compare({**output, "eyes": ["EYE_HASH 1 changed"]}, reference)

    def test_pinned_reference_requires_exact_bytes(self):
        path = self.path / "snapshot"
        path.write_bytes(b"expected data")
        sha = hashlib.sha256(path.read_bytes()).hexdigest()
        self.assertEqual(replay.pinned(path, sha), b"expected data")
        path.write_bytes(b"rewritten data")
        with self.assertRaisesRegex(ValueError, "SHA-256 mismatch"):
            replay.pinned(path, sha)

    def test_running_app_digest_must_match_without_ignoring_source_identity(self):
        commit, app = "f" * 40, "a" * 64
        (self.path / "artifact.json").write_text(json.dumps({
            "sourceCommit": commit, "appSha256": app, "firmwareVersion": "ffffff0",
        }))
        (self.path / "identity.json").write_text(json.dumps({
            "ok": True, "result": {"identity": {
                "board": "ESP32_S31_MOSAICO", "firmwareVersion": "ffffff0", "deviceId": "fixture",
            }},
        }))
        self.log("app", f"APP_SHA {app}\n")
        self.assertEqual(replay.check_identity(self.path, commit, app)["deviceId"], "fixture")
        self.log("app", "APP_SHA incorrect\n")
        with self.assertRaisesRegex(ValueError, "running app digest"):
            replay.check_identity(self.path, commit, app)
