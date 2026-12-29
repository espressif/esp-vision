# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

"""Check the actual P4 packer against BT.601 video-range color anchors."""

from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class H264Yuv420Tests(unittest.TestCase):
    def test_packed_rows_and_2x2_chroma(self):
        compiler = shutil.which("cc")
        if compiler is None:
            self.skipTest("a native C compiler is unavailable")
        implementation = (ROOT / "platform/h264.c").read_text()
        start = implementation.index("#define H264_YUV(")
        end = implementation.index("esp_err_t esp_vision_h264_encode(", start)
        prelude = "#include <assert.h>\n#include <stddef.h>\n#include <stdint.h>\n#include <string.h>\n"
        fixture = r"""
static void check_block(const uint8_t *pixels)
{
    int red = 0, green = 0, blue = 0;
    uint8_t expected[6], saved[8], result[8] = {0};
    memcpy(saved, pixels, 8);
    for (int i = 0; i < 4; i++) {
        int p = pixels[i * 2] | (pixels[i * 2 + 1] << 8);
        int r = p >> 11, g = (p >> 5) & 63, b = p & 31;
        r = (r << 3) | (r >> 2);
        g = (g << 2) | (g >> 4);
        b = (b << 3) | (b >> 2);
        red += r;
        green += g;
        blue += b;
        expected[1 + i + i / 2] = 16 + (66 * r + 129 * g + 25 * b + 128) / 256;
    }
    expected[0] = (128 * 1024 - 38 * red - 74 * green + 112 * blue + 512) / 1024;
    expected[3] = (128 * 1024 + 112 * red - 94 * green - 18 * blue + 512) / 1024;
    h264_pack_yuv420(result + 1, pixels, 2, 2);
    assert(result[0] == 0 && result[7] == 0);
    assert(memcmp(result + 1, expected, 6) == 0);
    assert(memcmp(pixels, saved, 8) == 0);
}

static void check_rgb565(void)
{
    uint8_t storage[9];
    uint8_t *pixels = storage + 1;
    uint32_t state = 42;
    for (unsigned p = 0; p < 65536; p++) {
        for (int i = 0; i < 8; i += 2) {
            pixels[i] = p & 255;
            pixels[i + 1] = p >> 8;
        }
        check_block(pixels);
        for (int i = 2; i < 8; i++) {
            state = 1664525u * state + 1013904223u;
            pixels[i] = state >> 24;
        }
        check_block(pixels);
    }
}

int main(void)
{
    check_rgb565();
    const uint8_t primaries[] = {
        0x00, 0xf8, 0x00, 0xf8, 0xe0, 0x07, 0xe0, 0x07,
        0x00, 0xf8, 0x00, 0xf8, 0xe0, 0x07, 0xe0, 0x07,
        0x1f, 0x00, 0x1f, 0x00, 0xff, 0xff, 0xff, 0xff,
        0x1f, 0x00, 0x1f, 0x00, 0xff, 0xff, 0xff, 0xff,
    };
    const uint8_t expected_primaries[] = {
         90, 82, 82,  54, 144, 144,
        240, 82, 82,  34, 144, 144,
        240, 41, 41, 128, 235, 235,
        110, 41, 41, 128, 235, 235,
    };
    /* Red/green/blue/white average to neutral chroma in one block. */
    const uint8_t mixed[] = {0x00, 0xf8, 0xe0, 0x07, 0x1f, 0x00, 0xff, 0xff};
    const uint8_t expected_mixed[] = {128, 82, 144, 128, 41, 235};
    const uint8_t dark[] = {0, 0, 0, 0, 0, 0, 0, 0};
    const uint8_t expected_dark[] = {128, 16, 16, 128, 16, 16};
    uint8_t storage[sizeof(expected_primaries) + 2];

    memset(storage, 0x5a, sizeof(storage));
    h264_pack_yuv420(storage + 1, primaries, 4, 4);
    assert(memcmp(storage + 1, expected_primaries, sizeof(expected_primaries)) == 0);
    assert(storage[0] == 0x5a && storage[sizeof(storage) - 1] == 0x5a);

    memset(storage, 0x5a, sizeof(storage));
    h264_pack_yuv420(storage + 1, mixed, 2, 2);
    assert(memcmp(storage + 1, expected_mixed, sizeof(expected_mixed)) == 0);
    assert(storage[0] == 0x5a && storage[1 + sizeof(expected_mixed)] == 0x5a);

    h264_pack_yuv420(storage + 1, dark, 2, 2);
    assert(memcmp(storage + 1, expected_dark, sizeof(expected_dark)) == 0);
    return 0;
}
"""
        with tempfile.TemporaryDirectory() as directory:
            source = Path(directory) / "packer.c"
            executable = Path(directory) / "packer"
            source.write_text(prelude + implementation[start:end] + fixture)
            subprocess.run(
                [compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", source, "-o", executable],
                check=True,
            )
            subprocess.run([executable], check=True)


if __name__ == "__main__":
    unittest.main()
