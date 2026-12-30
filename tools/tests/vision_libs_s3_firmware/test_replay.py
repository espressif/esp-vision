# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
import unittest

from replay import decode


class ReplayTest(unittest.TestCase):
    header = 'S3PROBE elf=abcd reset=1\n'

    def test_complete_and_reset(self):
        text = self.header + ''.join(f'S3MARK {i} 100\n' for i in range(414))
        self.assertEqual(decode(text, 'abcd')['completed'], 138)
        partial = self.header + 'S3MARK 0 50\nTask watchdog\nrst:0x3\nS3MARK 1 80'
        info = decode(partial, 'abcd')
        self.assertEqual(info['completed'], 0)
        self.assertEqual(info['last']['phase'], 'before_gc')
        self.assertEqual(len(info['signals']), 2)

    def test_mismatch(self):
        for log in ('', self.header * 2, self.header + 'S3MARK 1 0', 'S3PROBE elf=bad reset=0'):
            with self.assertRaises(ValueError):
                decode(log, 'abcd')


if __name__ == '__main__':
    unittest.main()
