# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Compare bilingual Libs benchmark tables with native diagnostic logs."""
import argparse
from pathlib import Path
import re

LIBS = Path(__file__).resolve().parents[3] / 'components/esp_vision_libs'
CASES = [
    ('P4X-EYE', '240×320', 'jpeg_encoder_encode_into', 'JPEG'),
    ('P4X-EYE', '480×480', 'jpeg_encoder_encode_into', 'JPEG'),
    ('P4X-EYE', '320×320', 'draw_image', 'direct-C'),
    ('P4X-EYE', '640×640', 'image_resize', 'PPA'),
    ('P4X-EYE', '320×240', 'image_convert', 'PIE'),
    ('S3-EYE', '319×48', 'image_binary', 'CP3'),
    ('S31-MOSAICO', '320×240', 'image_convert', 'PIE'),
]


def table(path):
    result = []
    for line in path.read_text().splitlines():
        if not re.match(r'^\| (P4X-EYE|S3-EYE|S31-MOSAICO) \|', line):
            continue
        board, case, before, after, ratio, backend = map(str.strip, line.strip('|').split('|'))
        expected, size, _, _ = CASES[len(result)]
        if board != expected or size not in case or not backend:
            raise ValueError(line)
        result.append((before, after, ratio))
    if len(result) != len(CASES):
        raise ValueError(path)
    return result


def one(lines, prefix, **filters):
    rows = [dict(token.split('=', 1) for token in line.split()[1:] if '=' in token)
            for line in lines if line.startswith(prefix + ' ')]
    row, = [r for r in rows if all(r.get(k) == str(v) for k, v in filters.items())]
    return row


def measurements(board, lines):
    if board == 'S3-EYE':
        if lines.count('S3_AB_PASS') != 1 or 'S3_AB_FAIL' in lines:
            raise ValueError(board)
        # The published sample is the tightly packed, out-of-place DI case.
        # D also has a 319-pixel case, but its source stride is 336 bytes.
        one(lines, 'S3_AB_START', mode='DI', mhz=240, psram=80)
        row = one(lines, 'S3_INVERT', name='pack.edge', w=319, h=48, offset=0, n=100,
                  status=0, guard=1, exact=1, dispatch=1, ahit=0, amask=0, ablocks=0,
                  bhit=4800, bmask=1 << 14, bblocks=91200)
        return [(row['a50'], row['b50'], int(row['n']))]
    if lines.count('ACCEL_PASS') != 1 or any(line.startswith('ACCEL_FAIL') for line in lines):
        raise ValueError(board)
    result = []
    if board == 'P4X-EYE':
        for w in (240, 480):
            if f'CONTRACT w={w} pass' not in lines:
                raise ValueError('Missing JPEG contract')
            for path in ('imlib', 'p4'):
                one(lines, 'JPEG', w=w, path=path, decoded=30)
        one(lines, 'DRAW', side=480, indexed_workspace=0)
        one(lines, 'SRM', w=480, h=480, scale='1.00', mismatch=0)
        for op, w, h, paths in [('jpeg', 240, 320, ('imlib', 'p4')), ('jpeg', 480, 480, ('imlib', 'p4')),
                                ('draw', 480, 480, ('imlib', 'indexed')), ('srm', 480, 480, ('cpu', 'libs_ppa'))]:
            group = lines
            if op == 'srm':
                start, = [i for i, line in enumerate(lines) if line.startswith('SRM w=480 h=480 scale=1.00 ')]
                group = lines[start + 1:start + 3]
            a, b = [one(group, 'TIME', op=op, path=p, w=w, h=h)['p50_us'] for p in paths]
            result.append((a, b, 30))
    yuv = one(lines, 'OP', name='yuyv.qvga.rgb', w=320, h=240, offset=0, status=0,
              exact=1, guard=1, dispatch=1, ahit=0, bmask=1)
    if int(yuv['bhit']) != int(yuv['n']) * 240:
        raise ValueError('Unexpected YUV dispatch')
    return result + [(yuv['a50'], yuv['b50'], int(yuv['n']))]


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for board in dict.fromkeys(case[0] for case in CASES):
        parser.add_argument('--' + board.lower(), type=Path, dest=board)
    args = vars(parser.parse_args())
    published = table(LIBS / 'README.md')
    if published != table(LIBS / 'README.zh_CN.md'):
        raise ValueError('Published timings differ')
    logs = {board: iter(measurements(board, path.read_text(errors='replace').splitlines()))
            for board, path in args.items() if path}
    for (board, size, api, backend), (_, _, ratio) in zip(CASES, published):
        print(board, size, api, backend, ratio, end=' ')
        if board not in logs:
            print('missing')
            continue
        a, b, n = next(logs[board])
        print(a, b, f'{int(a) / int(b):.3f}x', n, 'sample-count-match' if n == (100 if board == 'S3-EYE' else 30)
              else 'different-count')
