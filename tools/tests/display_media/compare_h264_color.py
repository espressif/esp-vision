# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare two h264_color.py captures and check decoded primaries using FFmpeg."""
import argparse
import base64
import hashlib
from pathlib import Path
import subprocess


def capture(path):
    lines = path.read_text().splitlines()
    if lines.count('COLOR_PASS') != 1:
        raise ValueError(f'{path} must contain one complete color run')
    return b''.join(base64.b64decode(line[4:], validate=True) for line in lines if line.startswith('NAL '))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('baseline', type=Path)
    parser.add_argument('candidate', type=Path)
    args = parser.parse_args()
    stream = capture(args.baseline)
    if not stream or stream != capture(args.candidate):
        raise ValueError('Missing or different H.264 bitstreams')
    pixels = subprocess.check_output([
        'ffmpeg', '-v', 'error', '-xerror', '-threads', '1', '-f', 'h264', '-i', '-',
        '-threads', '1', '-f', 'rawvideo', '-pix_fmt', 'rgb24', '-',
    ], input=stream)
    size = 320 * 240 * 3
    if len(pixels) != 4 * size:
        raise ValueError('Expected four decoded RGB frames')
    for index in range(4):
        for channel, x in enumerate((50, 160, 270)):
            offset = index * size + (120 * 320 + x) * 3
            rgb = pixels[offset:offset + 3]
            if rgb[channel] <= 200 or sum(rgb) - rgb[channel] >= 60:
                raise ValueError(f'Frame {index}, channel {channel}, got {tuple(rgb)}')
    print('H264_COLOR_PASS', len(stream), hashlib.sha256(stream).hexdigest())


if __name__ == '__main__':
    main()
