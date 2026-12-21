# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
#
# SPDX-License-Identifier: Apache-2.0
"""Exercise the IDF OTG handoff without opening a real serial device."""

import contextlib
import json
import os
from pathlib import Path
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, Mock, patch

from tools.tests.test_idf_app_flash import extension as ext


BOARD = 'ESP32_P4X_EYE'
MAC = 'aabbccddeeff'


def port(device='ttyACM0', pid=0x4023, product='ESP-VISION ESP32-P4X-EYE',
         serial=MAC, location='1-1:1.0'):
    return SimpleNamespace(device=device, pid=pid, vid=0x303a, product=product,
                           serial_number=serial, location=location)


class OtgFlashTests(unittest.TestCase):
    def setUp(self):
        self.runtime = port()
        self.rom = port('ttyACM1', 0x12, 'ESP32-P4', 'AA:BB:CC:DD:EE:FF', '1-1')
        self.returned = port('ttyACM2', 0x4003)
        self.ports = self.enterContext(patch.object(ext, 'usb_ports', return_value=[self.runtime]))
        self.enterContext(patch.object(ext.time, 'sleep'))
        self.access = self.enterContext(patch.object(os, 'access', return_value=True))
        self.serial = MagicMock()
        self.reset = Mock()
        self.loader = MagicMock()
        self.loader.CHIP_NAME = 'ESP32-P4'
        self.loader.read_mac.return_value = bytes.fromhex(MAC)
        self.loader.read_reg.side_effect = [0x7c, 0x78]
        self.esptool = Mock(__version__='4.12.0')
        self.esptool.detect_chip.return_value = contextlib.nullcontext(self.loader)
        self.enterContext(patch.dict(sys.modules, {
            'serial': SimpleNamespace(Serial=self.serial),
            'esptool': self.esptool,
            'esptool.reset': SimpleNamespace(USBJTAGSerialReset=self.reset),
        }))
        self.enterContext(patch.dict(os.environ))
        self.build = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.args = SimpleNamespace(board=BOARD, port=self.runtime.device, build_dir=str(self.build))
        self.configure()

    def configure(self, before='default_reset', after='hard_reset', chip='esp32p4'):
        (self.build / 'flasher_args.json').write_text(json.dumps({
            'extra_esptool_args': dict(chip=chip, before=before, after=after),
        }))

    def write(self, action, ctx, args, **options):
        self.assertEqual(args.port, 'esp-vision-otg://selected')
        config = json.loads((self.build / 'flasher_args.json').read_text())['extra_esptool_args']
        argv = ['--chip', config['chip'], '-p', args.port, '--before=' + config['before'],
                '--after=' + config['after'], 'write_flash', '@' + action + '_args']
        ext.program_otg(argv, *json.loads(os.environ['ESP_VISION_OTG_RUNTIME']))

    def run_flash(self, action='flash'):
        self.ports.side_effect = [[self.runtime], [self.runtime], [self.rom], [self.returned]]
        ext.flash_otg(self.write, self.runtime, action, None, self.args)

    def test_flash_reuses_verified_loader_and_rebinds_monitor(self):
        self.run_flash()
        self.reset.return_value.reset.assert_called_once_with()
        self.serial.assert_called_once_with('ttyACM0', 115200, timeout=1, exclusive=True)
        self.esptool.detect_chip.assert_called_once_with('ttyACM1', connect_mode='no_reset', connect_attempts=3)
        self.loader.write_reg.assert_called_once_with(0x50110008, 0, 4)
        self.esptool.main.assert_called_once_with([
            '--chip', 'esp32p4', '-p', 'ttyACM1', '--before=no_reset',
            '--after=no_reset_stub', 'write_flash', '@flash_args'], esp=self.loader)
        self.loader.hard_reset.assert_called_once()
        self.assertEqual(self.args.port, 'ttyACM2')
        self.assertNotIn('ESP_VISION_OTG_RUNTIME', os.environ)

    def test_only_reset_disconnect_can_be_resolved_by_runtime(self):
        self.loader.hard_reset.side_effect = OSError('detached')
        self.run_flash('app-flash')
        self.assertEqual(self.esptool.main.call_args.args[0][-1], '@app-flash_args')
        self.assertEqual(self.args.port, 'ttyACM2')

    def test_write_failure_is_not_retried_or_reported_as_reset(self):
        self.esptool.main.side_effect = OSError('write failed')
        with self.assertRaisesRegex(OSError, 'write failed'):
            self.run_flash()
        self.esptool.main.assert_called_once()
        self.loader.hard_reset.assert_not_called()
        self.loader.read_reg.assert_not_called()
        self.assertNotIn('ESP_VISION_OTG_RUNTIME', os.environ)

    def test_s31_no_stub_and_masked_latch_on_idf6(self):
        self.esptool.__version__ = '5.3.1'
        self.loader.CHIP_NAME = 'ESP32-S31'
        runtime = port('COM5', product='ESP-VISION ESP32-S31-MOSAICO ESP-Iris')
        self.ports.side_effect = [[runtime], [port('COM7', 0x20, 'ESP32-S31')]]
        argv = ['--chip', 'esp32s31', '-p', 'esp-vision-otg://selected', '--before=default-reset', '--after=hard-reset',
                '--no-stub', 'write-flash', '@app-flash_args', '--skip-flashed']
        ext.program_otg(argv, 'ESP32_S31_MOSAICO', 'COM5', MAC, '1-1')
        self.loader.write_reg.assert_called_once_with(0x20700008, 0, 4)
        self.esptool.main.assert_called_once_with([
            '--chip', 'esp32s31', '-p', 'COM7', '--before=no-reset', '--after=no-reset-stub',
            '--no-stub', 'write-flash', '@app-flash_args', '--skip-flashed'], esp=self.loader)

    def test_unrelated_ports_stay_native_and_s3_needs_product_identity(self):
        usj = port('COM1', 0x1001, 'USB JTAG/serial debug unit')
        s3 = port('COM2', 0x1001, 'ESP-VISION ESP32-S3-EYE')
        self.ports.return_value = [usj, self.rom, s3, port('COM3', 0x4002, 'ESP-Mosaico')]
        for path in ('COM1', 'COM3', self.rom.device, 'missing'):
            self.assertIsNone(ext.select_otg_runtime('ESP32_S3_EYE', path))
        self.assertIs(ext.select_otg_runtime('ESP32_S3_EYE', None), s3)
        with self.assertRaisesRegex(RuntimeError, 'selected'):
            ext.select_otg_runtime(BOARD, 'COM2')
        self.serial.assert_not_called()

    def test_missing_or_ambiguous_runtime_identity_is_rejected(self):
        self.ports.return_value = [self.runtime, port('ttyACM4', serial='0123456789ab')]
        with self.assertRaisesRegex(RuntimeError, 'Multiple'):
            ext.select_otg_runtime(BOARD, None)
        for candidate in [port(location=None), port(serial='unknown')]:
            self.ports.return_value = [candidate]
            with self.assertRaisesRegex(RuntimeError, 'identify'):
                ext.select_otg_runtime(BOARD, candidate.device)
        self.serial.assert_not_called()

    def test_reset_disabled_and_path_reuse_never_open_port(self):
        self.configure(before='no-reset')
        with self.assertRaisesRegex(RuntimeError, 'disabled'):
            self.run_flash()
        self.configure()
        self.ports.side_effect = [[port(serial='0123456789ab')]]
        with self.assertRaisesRegex(RuntimeError, 'changed'):
            ext.flash_otg(self.write, self.runtime, 'flash', None, self.args)
        self.serial.assert_not_called()

    def test_wrong_location_or_serial_cannot_complete_handoff(self):
        self.ports.return_value = [port('A', 0x12, location='1-2'), port('B', 0x12, serial='0123456789ab')]
        with patch.object(ext.time, 'monotonic', side_effect=[0, 1, 121]):
            with self.assertRaisesRegex(RuntimeError, 'Timed out'):
                ext.wait_otg_port(self.runtime, BOARD, rom=True)
        self.ports.return_value = [self.rom, self.rom]
        with self.assertRaisesRegex(RuntimeError, 'Ambiguous'):
            ext.wait_otg_port(self.runtime, BOARD, rom=True)

    def test_slow_usb_hub_can_reassign_both_ports(self):
        self.ports.side_effect = [[], [self.rom], [], [self.returned]]
        with patch.object(ext.time, 'monotonic', side_effect=[0, 1, 52, 53, 54, 115]):
            self.assertIs(ext.wait_otg_port(self.runtime, BOARD, rom=True), self.rom)
            self.assertIs(ext.wait_otg_port(self.runtime, BOARD, rom=False), self.returned)
        self.serial.assert_not_called()

    def test_unchanged_runtime_does_not_extend_download_timeout(self):
        with patch.object(ext.time, 'monotonic', side_effect=[0, 1, 11]):
            with self.assertRaisesRegex(RuntimeError, 'Timed out waiting for ROM'):
                ext.wait_otg_port(self.runtime, BOARD, rom=True)
        self.serial.assert_not_called()

    @unittest.skipUnless(os.name == 'posix', 'udev permissions only apply to device paths')
    def test_wait_for_read_write_permissions_without_opening_tty(self):
        self.ports.return_value = [self.rom]
        self.access.side_effect = [False, True]
        self.assertIs(ext.wait_otg_port(self.runtime, BOARD, rom=True), self.rom)
        self.assertEqual(self.ports.call_count, 2)
        self.access.assert_called_with(self.rom.device, os.R_OK | os.W_OK)
        self.serial.assert_not_called()

    def test_failed_build_never_requests_download(self):
        with self.assertRaisesRegex(RuntimeError, 'build failed'):
            ext.flash_otg(Mock(side_effect=RuntimeError('build failed')), self.runtime, 'flash', None, self.args)
        self.serial.assert_not_called()
        self.assertEqual(self.args.port, self.runtime.device)
        self.assertNotIn('ESP_VISION_OTG_RUNTIME', os.environ)

    def test_wrong_build_target_stops_before_reset(self):
        self.configure(chip='esp32s3')
        with self.assertRaisesRegex(RuntimeError, 'Build target'):
            self.run_flash()
        self.serial.assert_not_called()

    def test_no_reset_after_write_is_preserved(self):
        self.configure(after='no_reset')
        self.run_flash()
        self.esptool.main.assert_called_once()
        self.loader.hard_reset.assert_not_called()
        self.loader.write_reg.assert_not_called()

    def test_native_commands_are_forwarded_to_the_correct_tool(self):
        for tool, prefix in [('esptool.py', ['esptool.py']), ('esptool', ['-m', 'esptool'])]:
            with self.subTest(tool=tool), patch.object(os, 'execv', side_effect=SystemExit) as execute:
                with self.assertRaises(SystemExit):
                    ext.esptool_wrapper(tool, '--chip', 'esp32p4', 'elf2image')
                execute.assert_called_once_with(sys.executable,
                                                [sys.executable, *prefix, '--chip', 'esp32p4', 'elf2image'])
        self.serial.assert_not_called()

    def test_wrong_chip_or_mac_stops_before_register_access(self):
        for chip, mac in [('ESP32-S3', MAC), ('ESP32-P4', '112233445566')]:
            self.loader.CHIP_NAME = chip
            self.loader.read_mac.return_value = bytes.fromhex(mac)
            with self.assertRaisesRegex(RuntimeError, 'factory MAC'):
                self.run_flash()
        self.loader.read_reg.assert_not_called()
        self.esptool.main.assert_not_called()

    def test_latch_readback_failure_stops_before_reset(self):
        self.loader.read_reg.side_effect = [0x7c, 0x7c]
        with self.assertRaisesRegex(RuntimeError, 'latch'):
            self.run_flash()
        self.esptool.main.assert_called_once()
        self.loader.hard_reset.assert_not_called()


if __name__ == '__main__':
    unittest.main()
