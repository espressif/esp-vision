# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check that a good stream run cannot hide a bad final UVC reset."""
import contextlib
import io
from pathlib import Path
import tempfile
import unittest

from vision_uvc.report import report


class UvcReportTest(unittest.TestCase):
    def test_final_reset(self):
        last = 'UVC_STATS 2 0 0 0 2 2 2 0 2 2 4 0 2 2 0 0'
        lines = [
            'UVC_STATS ' + '0 ' * 16,
            'UVC_CALLS 0 320 240 1024 1 1 8 8',
            'UVC_STATS 1 0 0 0 1 1 1 0 1 1 2 0 1 1 0 0',
            'UVC_CALLS 1 320 240 1024 1 0 8 8', last,
        ]
        with tempfile.TemporaryDirectory() as tmp, contextlib.redirect_stdout(io.StringIO()):
            path = Path(tmp) / 'run.log'
            path.write_text('\n'.join([*lines, last, 'UVC_PASS']))
            report(path)
            path.write_text('\n'.join([*lines, last[:-1] + '1024', 'UVC_PASS']))
            with self.assertRaisesRegex(ValueError, 'final reset'):
                report(path)
