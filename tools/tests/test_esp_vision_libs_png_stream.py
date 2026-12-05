# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Exercise bounded PNG chunk filtering without relying on libpng internals."""
import os
import shutil
import struct
import subprocess
import tempfile
import unittest
import zlib
from pathlib import Path
from tools.tests.test_esp_vision_libs_png_preflight import header

ROOT = Path(__file__).resolve().parents[2]
COMPONENT = ROOT / "components/esp_vision_libs"


def chunk(name, data=b""):
    return struct.pack(">I", len(data)) + name + data + struct.pack(">I", zlib.crc32(name + data))


class PngStreamTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        compiler = shutil.which("cc")
        if not compiler:
            raise unittest.SkipTest("C compiler is required")
        work = Path(os.environ.get("ESP_VISION_WORK_DIR", ROOT.parent / ".esp-vision/libs-tests"))
        work.mkdir(parents=True, exist_ok=True)
        cls.temp = tempfile.TemporaryDirectory(prefix="png-stream-", dir=work)
        cls.addClassCleanup(cls.temp.cleanup)
        cls.binary = Path(cls.temp.name) / "stream"
        source = Path(cls.temp.name) / "runner.c"
        source.write_text('''#include "png_stream.h"
#include <stdio.h>
#include <stdlib.h>
static unsigned char input[1048576];
int main(int argc, char **argv) {
    size_t n = fread(input, 1, sizeof(input), stdin);
    size_t block = argc > 1 ? strtoul(argv[1], NULL, 10) : 1;
    size_t remaining = argc > 2 ? strtoul(argv[2], NULL, 10) : (size_t)-1;
    unsigned char output[4096];
    if (!block || block > sizeof(output)) return 2;
    evl_png_stream_t stream;
    evl_png_stream_init(&stream, (esp_vision_libs_bytes_view_t){input, n});
    int status = ESP_VISION_LIBS_OK;
    while (!stream.end_seen && status == ESP_VISION_LIBS_OK) {
        size_t count = remaining < block ? remaining : block;
        if (!count) break;
        status = evl_png_stream_read(&stream, output, count);
        if (status == ESP_VISION_LIBS_OK) fwrite(output, 1, count, stdout);
        remaining -= count;
    }
    if (status == ESP_VISION_LIBS_OK) status = evl_png_stream_finish(&stream);
    fprintf(stderr, "%d\\n", status);
    return 0;
}
''')
        subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-pedantic-errors",
                        "-I", str(COMPONENT / "include"), "-I", str(COMPONENT / "src/backends/png"),
                        str(source), str(COMPONENT / "src/backends/png/png_stream.c"), "-o", str(cls.binary)],
                       check=True, env={**os.environ, "TMPDIR": cls.temp.name, "TMP": cls.temp.name, "TEMP": cls.temp.name})

    def run_stream(self, data, block=1, expected=None):
        args = [str(self.binary), str(block)]
        if expected is not None:
            args.append(str(expected))
        result = subprocess.run(args, input=data, capture_output=True, check=True)
        return int(result.stderr), result.stdout

    def test_skips_large_ancillary_without_changing_forwarded_chunks(self):
        ihdr = header()
        idat = chunk(b"IDAT", b"abc") + chunk(b"IDAT")
        iend = chunk(b"IEND")
        source = ihdr + chunk(b"tEXt", b"x" * 200000) + chunk(b"tRNS", b"\0\0") + idat + chunk(b"fdAT", b"animation") + iend
        expected = ihdr + chunk(b"tRNS", b"\0\0") + idat + iend
        for block in (1, 2, 3, 8, 13, 4096):
            status, output = self.run_stream(source, block, len(expected))
            self.assertEqual(status, 0)
            self.assertEqual(output, expected)

    def test_corruption_unknown_critical_order_and_tail(self):
        ihdr, idat, iend = header(), chunk(b"IDAT", b"abc"), chunk(b"IEND")
        bad_crc = chunk(b"tEXt", b"bad")[:-1] + b"\0"
        for extra in (bad_crc, chunk(b"ABcD", b"bad"), struct.pack(">I", 0x7fffffff) + b"tEXt"):
            self.assertEqual(self.run_stream(ihdr + extra + idat + iend)[0], 8)
        self.assertEqual(self.run_stream(ihdr + chunk(b"ABCD", b"future") + idat + iend)[0], 2)
        self.assertEqual(self.run_stream(ihdr + idat + chunk(b"tEXt") + idat + iend)[0], 8)
        self.assertEqual(self.run_stream(ihdr + idat + iend + b"tail")[0], 8)
        self.assertEqual(self.run_stream(ihdr + idat[:-1])[0], 8)
        self.assertEqual(self.run_stream(ihdr + idat[:-1] + bytes([idat[-1] ^ 1]) + iend)[0], 8)


if __name__ == "__main__":
    unittest.main()
