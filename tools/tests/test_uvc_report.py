# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Offline V4L2 packet accounting, including failed strict captures."""

import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import zlib

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from uvc_report import audit_capture
import test_uvc


def jpeg(color):
    out = io.BytesIO()
    Image.new('RGB', (320, 240), color).save(out, 'JPEG')
    return out.getvalue()


class UvcReportTests(unittest.TestCase):
    def capture(self, rows):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        path = Path(directory.name) / 'capture.mjpeg'
        path.write_bytes(b''.join(frame for _, frame in rows))
        path.with_suffix('.framecrc').write_text('#tb 0: 1/1000\n' + ''.join(
            f'0,{ms},{ms},100,{len(frame)},0x{zlib.adler32(frame, 0):08x}\n' for ms, frame in rows))
        return path

    def test_strict_acceptance_keeps_evidence_and_fails_on_29_of_30(self):
        frame = jpeg('red')
        process = Mock()
        process.wait.return_value = 0

        def capture(command, **kwargs):
            self.assertEqual(command[-2], 'framecrc')
            sidecar = Path(command[-1])
            count = int(command[command.index('-frames:v') + 1])
            rows = [(i * 100, b'' if i == 7 else frame) for i in range(count)]
            fixture = self.capture(rows)
            sidecar.write_bytes(fixture.with_suffix('.framecrc').read_bytes())
            sidecar.with_suffix('.mjpeg').write_bytes(fixture.read_bytes())
            return process

        with tempfile.TemporaryDirectory() as directory, patch.object(test_uvc, 'subprocess') as host:
            host.Popen.side_effect = capture
            host.run.side_effect = lambda command, **kwargs: Mock(
                returncode=0, stderr='', stdout='MJPG 320x240' if command[0] == 'v4l2-ctl' else '{"ok":true}')
            args = ['test_uvc.py', '--port', 'cdc', '--video', 'video', '--device-cli', 'cli',
                    '--output-dir', directory]
            with patch.object(sys, 'argv', args), self.assertRaisesRegex(ValueError, '30 complete UVC frames; decoded 29'):
                test_uvc.main()
            report = json.loads((Path(directory) / 'report.json').read_text())
            self.assertEqual(report['results'][-1]['status'], 'failed')
            self.assertEqual(report['captures']['fixed-red']['empty'], [7])
            self.assertEqual(report['captures']['fixed-red']['decoded'], 29)
            self.assertTrue((Path(directory) / 'cleanup.log').exists())

    def test_window_and_whole_capture_are_separate(self):
        logo, frame = jpeg('white'), jpeg('red')
        path = self.capture([(0, logo), (100, frame), (300, b''), (400, frame[:-2]),
                             (500, frame), (600, frame), (700, frame), (800, frame),
                             (900, frame), (1000, frame)])
        path.with_name('capture-video.log').write_text('Dequeued v4l2 buffer contains corrupted data (2146 bytes).')
        report = audit_capture(path, (320, 240), 10, window=(0, 1), logo=logo)
        self.assertEqual(report['slots'], 10)
        self.assertEqual(report['empty'], [2])
        self.assertEqual(report['gap_ms'], {2: 200})
        self.assertEqual(report['v4l2_corrupt_bytes'], [2146])
        self.assertEqual(list(report['bad']), [3])
        self.assertEqual(report['decoded'], 8)
        self.assertEqual(report['window'], dict(seconds=[0, 1], frames=6, distinct=1, fps=6))

    def test_rejoining_split_jpegs_cannot_hide_damage(self):
        frame = jpeg('red')
        path = self.capture([(0, frame[:-2]), (100, frame[-2:] + frame)])
        report = audit_capture(path, (320, 240), 10)
        self.assertEqual(report['decoded'], 0)
        self.assertEqual(list(report['bad']), [0, 1])

    def test_unmatched_bytes_crc_and_timestamp_errors_are_fatal(self):
        frame = jpeg('red')
        for rows, data in [([(0, frame)], frame + b'x'), ([(0, frame)], b'x' + frame[1:]),
                           ([(0, frame), (0, frame)], frame * 2)]:
            path = self.capture(rows)
            path.write_bytes(data)
            with self.assertRaises(ValueError):
                audit_capture(path, (320, 240), 10)


if __name__ == '__main__':
    unittest.main()
