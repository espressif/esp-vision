# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
import unittest

from benchmarks import measurements


class ThresholdBenchmarkTest(unittest.TestCase):
    start = 'S3_AB_START mode=DI core=0 mhz=240 psram=80'
    row = ('S3_INVERT name=pack.edge w=319 h=48 offset=0 n=100 a50=1070 b50=244 '
           'ahit=0 bhit=4800 amask=0 bmask=16384 ablocks=0 bblocks=91200 '
           'status=0 exact=1 guard=1 dispatch=1')

    def test_separate_output(self):
        lines = [self.start, self.row, self.row.replace('pack.edge', 'pack.inplace'), 'S3_AB_PASS']
        self.assertEqual(measurements('S3-EYE', lines), [('1070', '244', 100)])

    def test_reject_wrong_layout_or_incomplete_evidence(self):
        for old, new in [('pack.edge', 'pack.inplace'), ('n=100', 'n=30'), ('bhit=4800', 'bhit=4799'),
                         ('bblocks=91200', 'bblocks=91199'), ('exact=1', 'exact=0'), ('guard=1', 'guard=0')]:
            with self.subTest(field=old), self.assertRaises(ValueError):
                measurements('S3-EYE', [self.start, self.row.replace(old, new), 'S3_AB_PASS'])

    def test_reject_failed_attempt_before_retry(self):
        with self.assertRaises(ValueError):
            measurements('S3-EYE', ['S3_AB_FAIL', self.start, self.row, 'S3_AB_PASS'])

    def test_reject_padded_diagnostic(self):
        common = ('S3_OP name=pack.edge w=319 h=48 offset=0 pad=17 n=100 soak=0 '
                  'status=0 exact=1 guard=1 dispatch=1 hash=68d4fddd')
        lines = [self.start.replace('mode=DI', 'mode=D'), common + ' arm=0 p50=1240 hits=0 mask=0',
                 common + ' arm=1 p50=447 hits=4800 mask=16384', 'S3_AB_PASS']
        with self.assertRaises(ValueError):
            measurements('S3-EYE', lines)


if __name__ == '__main__':
    unittest.main()
