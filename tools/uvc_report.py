#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Audit a V4L2 MJPEG capture alongside FFmpeg's stream-copy framecrc."""

import argparse
from fractions import Fraction
import io
import json
from pathlib import Path
import re
import zlib

from PIL import Image

from uvc_frames import decode_mjpeg_frames


def read_packets(path):
    data = path.read_bytes()
    cursor = 0
    base = None
    packets = []
    for line in path.with_suffix('.framecrc').read_text().splitlines():
        if line.startswith('#tb 0:'):
            base = Fraction(line.split(':', 1)[1].strip())
        elif line and not line.startswith('#'):
            fields = line.split(',')
            if not base or base <= 0 or int(fields[0]) != 0:
                raise ValueError('Expected one stream with a positive time base')
            pts = int(fields[2]) * base
            length = int(fields[4])
            payload = data[cursor:cursor + length]
            if len(payload) != length or zlib.adler32(payload, 0) != int(fields[5], 16):
                raise ValueError(f'MJPEG/framecrc mismatch at packet {len(packets)}')
            if packets and pts <= packets[-1][0]:
                raise ValueError('Non-increasing UVC timestamps')
            packets.append((pts, payload))
            cursor += length
    if not packets or cursor != len(data):
        raise ValueError('Missing UVC packets or unaccounted MJPEG bytes')
    return packets


def audit_capture(path, size, fps, *, alternative_sizes=(), window=None, logo=None):
    packets = read_packets(path)
    empty = [i for i, (_, data) in enumerate(packets) if not data]
    bad = {}
    valid = {}

    # Batch strict decoding for speed. Split failed batches to localize damage.
    def check(indices):
        if not indices:
            return
        payloads = [packets[i][1] for i in indices]
        try:
            frames = decode_mjpeg_frames(b''.join(payloads), len(indices), size,
                                          alternative_sizes=alternative_sizes)
            if frames != payloads:
                raise ValueError('JPEG boundaries differ from V4L2 packet boundaries')
        except (ValueError, OSError, SyntaxError) as error:
            if len(indices) == 1:
                bad[indices[0]] = str(error)
                return
            mid = len(indices) // 2
            check(indices[:mid])
            check(indices[mid:])
        else:
            valid.update(zip(indices, frames))

    check([i for i, (_, data) in enumerate(packets) if data])
    gaps = {i: round(float((b[0] - a[0]) * 1000), 3)
            for i, (a, b) in enumerate(zip(packets, packets[1:]), 1)
            if (b[0] - a[0]) * fps > Fraction(3, 2)}
    result = dict(slots=len(packets), decoded=len(valid), empty=empty, bad=bad, gap_ms=gaps)
    log = path.with_name(path.stem + '.log' if path.stem.endswith('-video') else path.stem + '-video.log')
    if log.exists():
        result['v4l2_corrupt_bytes'] = [int(n) for n in re.findall(
            r'Dequeued v4l2 buffer contains corrupted data \((\d+) bytes\)', log.read_text(errors='replace'))]
    if window:
        start, end = window
        if start < packets[0][0] or end <= start or end > packets[-1][0] + Fraction(1, fps):
            raise ValueError('Capture does not cover the requested time window')
        selected = []
        for i, frame in valid.items():
            if start <= packets[i][0] < end and frame != logo:
                with Image.open(io.BytesIO(frame)) as image:
                    if image.size == size:
                        selected.append(frame)
        result['window'] = dict(seconds=[start, end], frames=len(selected), distinct=len(set(selected)),
                                fps=round(len(selected) / (end - start), 3))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('capture', type=Path)
    parser.add_argument('--size', type=int, nargs=2, default=(320, 240), metavar=('WIDTH', 'HEIGHT'))
    parser.add_argument('--fps', type=int, default=10)
    parser.add_argument('--window', type=int, nargs=2, metavar=('START', 'END'))
    parser.add_argument('--logo', type=Path, help='exclude this exact JPEG from window counts')
    args = parser.parse_args()
    if min(*args.size, args.fps) <= 0:
        parser.error('dimensions and fps must be positive')
    report = audit_capture(args.capture, tuple(args.size), args.fps, alternative_sizes=((320, 240),),
                           window=args.window, logo=args.logo.read_bytes() if args.logo else None)
    print(json.dumps(report, indent=2))
    raise SystemExit(int(bool(report['bad'] or report['empty'])))
