# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise the S3 CLI receipt reader with isolated device script imports."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


class S3ReceiptTest(unittest.TestCase):
    def test_board_and_device_are_both_part_of_run_identity(self):
        with tempfile.TemporaryDirectory() as tmp:
            runs = Path(tmp) / 'runs'
            runs.mkdir()
            for tag, board in [('A1', 'ESP32_S3_EYE'), ('B1', 'ESP32_S3_DEVKITC_UVC'), ('D', 'ESP32_P4X_EYE')]:
                identity = dict(board=board, deviceId='same-chip')
                runtime = dict(state='ready', scriptRunning=False)
                meta = dict(ok=True, result=dict(identity=identity, runtime=runtime))
                result = dict(ok=True, result=dict(ok=True, outputTruncated=False))
                (runs / f'{tag}-id.json').write_text(json.dumps(meta))
                (runs / f'{tag}.json').write_text(json.dumps(result))
                (runs / f'{tag}.ndjson').write_text(json.dumps(dict(event='python.output', data='sample')))
                (runs / f'{tag}.out').write_text('sample')
            script = """
from pathlib import Path
import sys
from report import receipt
root = Path(sys.argv[1])
eye, lines = receipt(root, 'A1')
uvc, other = receipt(root, 'B1')
assert eye != uvc and lines == other == ['sample']
try:
    receipt(root, 'D')
except ValueError as error:
    assert str(error) == 'D board'
else:
    raise AssertionError('accepted non-S3 receipt')
"""
            subprocess.run([sys.executable, '-c', script, tmp], check=True,
                           cwd=Path(__file__).parent / 'vision_libs_s3_firmware')
