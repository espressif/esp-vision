# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check board-selected Libs defaults before an IDF project is configured."""
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from unittest.mock import patch
import unittest

ROOT = Path(__file__).resolve().parents[2]


class FirmwareLibsConfigTests(unittest.TestCase):
    def test_libs_defaults_follow_explicit_board_overrides(self):
        sys.path.insert(0, str(ROOT / 'docs'))
        self.addCleanup(sys.path.remove, str(ROOT / 'docs'))
        from targets import BOARD_ROOT, LIBS_DEFAULTS, enabled_libs_defaults

        barcode = 'CONFIG_ESP_VISION_LIBS_BARCODE'
        expected = {'EQUES_EQ5M', 'ESP32_P4X_EYE', 'ESP32_P4X_FUNCTION_EV_BOARD'}
        supported = {
            path.parent.name for path in BOARD_ROOT.glob('*/boardconfig.h')
            if barcode in enabled_libs_defaults(path.parent.name)
        }
        self.assertEqual(supported, expected)
        presets = {
            'EQUES_EQ5M': 'sdkconfig.eques_eq5m',
            'ESP32_P4X_EYE': 'sdkconfig.p4x_eye',
            'ESP32_P4X_FUNCTION_EV_BOARD': 'sdkconfig.p4x_function_ev_board',
        }
        for board, preset in presets.items():
            self.assertIn(f'{barcode}=y', (BOARD_ROOT / board / 'port' / preset).read_text().splitlines())
        self.assertEqual(list(BOARD_ROOT.glob('*/sdkconfig.esp_vision_libs')), [])

        image = 'CONFIG_ESP_VISION_LIBS_IMAGE'
        with tempfile.TemporaryDirectory(prefix='firmware-libs-config-') as directory:
            work = Path(directory)
            common = work / LIBS_DEFAULTS.name
            common.write_text(f'{image}=y\n')
            port = work / 'custom' / 'port'
            port.mkdir(parents=True)
            (port / 'mpconfigboard.cmake').write_text(
                'set(SDKCONFIG_DEFAULTS\n'
                '    boards/custom/sdkconfig.device\n'
                '    boards/custom/sdkconfig.board\n'
                ')\n')
            (port / 'sdkconfig.device').write_text(f'{barcode}=y\n')
            (port / 'sdkconfig.board').write_text(f'# {image} is not set\n')
            (port / 'sdkconfig.undeclared').write_text(f'# {barcode} is not set\n')
            with patch('targets.BOARD_ROOT', work), patch('targets.LIBS_DEFAULTS', common):
                self.assertEqual(enabled_libs_defaults('custom'), {barcode, image})
                (port / 'sdkconfig.board').write_text(f'# {barcode} is not set\n')
                self.assertEqual(enabled_libs_defaults('custom'), {image})

    def test_inference_module_pages_follow_board_backend_defaults(self):
        sys.path.insert(0, str(ROOT / 'docs'))
        self.addCleanup(sys.path.remove, str(ROOT / 'docs'))
        from targets import TARGET_CAPABILITIES, _read_module_targets, unavailable_module_pages

        for target in TARGET_CAPABILITIES:
            excluded = unavailable_module_pages(target)
            self.assertNotIn('api-reference/espdl.rst', excluded)
            self.assertNotIn('api-reference/tflite.rst', excluded)
        board_targets = {'esp32s31': ('no-inference',), 'esp32p4': ('espdl-only',), 'esp32s3': ('tflite-only',)}
        modules = _read_module_targets(board_targets, {
            'no-inference': set(),
            'espdl-only': {'CONFIG_ESP_VISION_LIBS_ESPDL'},
            'tflite-only': {'CONFIG_ESP_VISION_LIBS_TFLITE'},
        })
        self.assertNotIn('espdl', modules['esp32s31'])
        self.assertNotIn('tflite', modules['esp32s31'])
        self.assertIn('espdl', modules['esp32p4'])
        self.assertNotIn('tflite', modules['esp32p4'])
        self.assertIn('tflite', modules['esp32s3'])
        self.assertNotIn('espdl', modules['esp32s3'])
        self.assertIn('h264', modules['esp32p4'])
        self.assertNotIn('h264', modules['esp32s31'])

    def test_python_image_policy_preserves_board_defaults(self):
        compiler = shutil.which('cc')
        if not compiler:
            self.skipTest('C compiler unavailable')
        source = (
            '#include "py_image_config.h"\n'
            'ESP_VISION_PY_IMAGEIO ESP_VISION_PY_IMAGE_FILE_IO ESP_VISION_PY_LINE_SEGMENTS\n'
        )
        overrides = {
            'ESP32_S31_CHATBOT': (1, 1, 0),
            'ESP32_S31_MOSAICO': (1, 1, 0),
            'TEMPLATE': (0, 0, 1),
        }
        for board_config in sorted((ROOT / 'boards').glob('*/boardconfig.h')):
            board = board_config.parent.name
            with self.subTest(board=board):
                result = subprocess.run(
                    [compiler, '-E', '-P', '-x', 'c', '-I', str(ROOT / 'modules'),
                     '-I', str(board_config.parent), '-'],
                    input=source, capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stderr)
                values = tuple(map(int, result.stdout.strip().splitlines()[-1].replace('(', '').replace(')', '').split()))
                self.assertEqual(values, overrides.get(board, (1, 1, 1)))
