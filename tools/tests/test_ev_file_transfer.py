# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Run the actual native binary upload engine against a FAT-like POSIX test volume."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class FileTransferTests(unittest.TestCase):
    def test_native_engine_and_failure_lifecycles(self):
        compiler = shutil.which('cc')
        if not compiler:
            self.skipTest('C compiler unavailable')
        with tempfile.TemporaryDirectory(prefix='ev-file-transfer-') as directory:
            out = Path(directory)
            volume = out / 'flash'
            sd_volume = out / 'sdcard'
            volume.mkdir()
            sd_volume.mkdir()
            # Copy the implementation unchanged so the test HAL shadows IDF headers.
            source = out / 'ev_file_transfer.c'
            shutil.copyfile(ROOT / 'platform/ev_file_transfer.c', source)
            # Link the production alias resolver without the IDF media backend.
            routing = out / 'routing.c'
            storage = (ROOT / 'platform/storage.c').read_text()
            start = storage.index('esp_vision_storage_volume_t esp_vision_storage_path_volume(')
            end = storage.index('\n}', start) + 2
            routing.write_text('#include <string.h>\n#include "storage.h"\n' + storage[start:end] + '\n')
            options = [compiler, '-std=c11', '-Wall', '-Wextra', '-Werror',
                       '-I' + str(ROOT / 'tools/tests/ev_file_transfer_stubs'),
                       '-I' + str(ROOT / 'platform'), '-pthread']
            subprocess.run([*options, f'-DESP_VISION_STORAGE_FLASH_PATH="{volume}"',
                            f'-DESP_VISION_STORAGE_SDCARD_PATH="{sd_volume}"',
                            '-Dwrite=ev_test_write', '-Dclose=ev_test_close',
                            '-Dfsync=ev_test_fsync', '-Drename=ev_test_rename',
                            '-c', str(source), '-o', str(out / 'engine.o')], check=True)
            subprocess.run([*options, str(ROOT / 'tools/tests/ev_file_transfer_test.c'),
                            str(routing), str(out / 'engine.o'), '-lcrypto', '-o', str(out / 'test')], check=True)
            subprocess.run([str(out / 'test'), str(volume), str(sd_volume)], check=True)
