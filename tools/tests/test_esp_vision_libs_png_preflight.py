# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Check the allocation-free PNG header preflight against independently built headers."""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "components/esp_vision_libs"


def header(width=3, height=5, depth=8, color=0, compression=0, filtering=0, interlace=0):
    data = struct.pack(">IIBBBBB", width, height, depth, color, compression, filtering, interlace)
    chunk = b"IHDR" + data
    return b"\x89PNG\r\n\x1a\n" + struct.pack(">I", len(data)) + chunk + struct.pack(">I", zlib.crc32(chunk))


class PngPreflightTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("cc")
        if not compiler:
            raise unittest.SkipTest("C compiler is required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tests"))
        work.mkdir(parents=True, exist_ok=True)
        cls.temp = tempfile.TemporaryDirectory(prefix="png-preflight-", dir=work)
        cls.addClassCleanup(cls.temp.cleanup)
        cls.binary = Path(cls.temp.name) / "preflight"
        source = Path(cls.temp.name) / "runner.c"
        source.write_text('''#include "png_preflight.h"
#include <stdio.h>
int main(void) {
    unsigned char input[64]; size_t n = fread(input, 1, sizeof(input), stdin);
    uint32_t w = 123, h = 456;
    esp_vision_libs_bytes_view_t bytes = {input, n};
    int status = evl_png_preflight(bytes, &w, &h);
    printf("%d %u %u\\n", status, w, h);
    return 0;
}
''')
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                        "-I", str(COMPONENT / "include"), "-I", str(COMPONENT / "src/backends/png"),
                        str(source), str(COMPONENT / "src/backends/png/png_preflight.c"), "-o", str(cls.binary)],
                       check=True, env={**os.environ, "TMPDIR": cls.temp.name, "TMP": cls.temp.name, "TEMP": cls.temp.name})

    def check(self, data, status, width=123, height=456):
        result = subprocess.run([str(self.binary)], input=data, capture_output=True, check=True)
        self.assertEqual(result.stdout.decode().strip(), f"{status} {width} {height}")

    def test_all_color_depth_interlace_combinations(self):
        legal = {0: (1, 2, 4, 8, 16), 2: (8, 16), 3: (1, 2, 4, 8), 4: (8, 16), 6: (8, 16)}
        for color in range(8):
            for depth in (1, 2, 4, 8, 16):
                for interlace in (0, 1):
                    with self.subTest(color=color, depth=depth, interlace=interlace):
                        valid = depth in legal.get(color, ())
                        self.check(header(depth=depth, color=color, interlace=interlace),
                                   0 if valid else 8, 3 if valid else 123, 5 if valid else 456)

    def test_invalid_header_and_format_classification(self):
        good = header()
        for length in range(len(good)):
            self.check(good[:length], 8)
        for prefix in (b"\xff\xd8", b"BM", b"P2", b"P3", b"P5", b"P6"):
            self.check(prefix, 1)
        for data in (header(width=0), header(height=0), header(width=0x80000000),
                     header(compression=1), header(filtering=1), header(interlace=2),
                     good[:-1] + bytes([good[-1] ^ 1]), good[:12] + b"XXXX" + good[16:]):
            self.check(data, 8)
        self.check(header(width=32768), 2)
        self.check(header(height=32768), 2)
        self.check(header(width=32767, height=32767), 0, 32767, 32767)
        self.check(good + b"unread trailing bytes", 0, 3, 5)


if __name__ == "__main__":
    unittest.main()
