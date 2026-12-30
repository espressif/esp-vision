# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
import unittest

from startup import inspect


class StartupTest(unittest.TestCase):
    def test_retry(self):
        events = list(inspect('rst:0x17 (CHIP_USB_UART_RESET)\nStore access fault\nMEPC : 0x40000000\n'
                              'rst:0xc (SW_CPU_RESET)\nCalling app_main()\n'))
        self.assertEqual([e['state'] for e in events], ['fault_without_prior_entry', 'entered'])
        self.assertEqual(events[0]['registers']['MEPC'], '0x40000000')

    def test_incomplete(self):
        with self.assertRaises(ValueError):
            list(inspect('Calling app_main()'))
        self.assertEqual(next(inspect('rst:0x1 (POWERON)'))['state'], 'no_entry_record')
        self.assertEqual(next(inspect('rst:0x1 (POWERON)\nCalling app_main()\nGuru Meditation'))['state'],
                         'fault_after_entry')


if __name__ == '__main__':
    unittest.main()
