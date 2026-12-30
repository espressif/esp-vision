# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0
"""Validate the S3 ABBA captures against linked binaries and report production timing."""

import argparse
import csv
import hashlib
import re
from pathlib import Path

KEY = 'name w h offset pad soak expect'.split()
APP = 'vision_libs_s3_cp3'


def require(condition, detail):
    if not condition:
        raise ValueError(detail)


def check(row, **fields):
    for field, value in fields.items():
        require(row[field] == str(value), (field, value, row))


def rows(lines, tag, count):
    found = [dict(item.split('=', 1) for item in line.split()[1:])
             for line in lines if line.startswith(tag + ' ')]
    require(len(found) == count, (tag, len(found), count))
    return found


def capture(args, build, run, mode):
    path = args.builds / build
    image = (path / (APP + '.bin')).read_bytes()
    digest = hashlib.sha256((path / (APP + '.elf')).read_bytes()).hexdigest()
    # ESP-IDF places the app descriptor's ELF hash at 0xb0 in this image format.
    require(image[:1] == b'\xe9' and digest == image[176:208].hex(), build)
    log_path = args.runs / (run + '.log')
    log = log_path.read_bytes()
    lines = log.decode(errors='replace').splitlines()
    check(*rows(lines, 'S3_AB_START', 1), mode=mode, core=0, mhz=240, psram=80, elf=digest)
    require(lines.count('S3_AB_PASS') == 1 and 'S3_AB_FAIL' not in lines, run)
    require(not any(marker in log for marker in (b'task_wdt:', b'Guru Meditation', b'Backtrace:', b'assert failed:')),
            f'{run} contains a watchdog or panic report')
    args.receipts.append(dict(run=run, build=build, linked_log=int(log_path.is_symlink()), elf=digest, size=len(image),
                              bin_sha256=hashlib.sha256(image).hexdigest(),
                              log_sha256=hashlib.sha256(log).hexdigest()))
    return lines


def expected_cases():
    """Check case identity and required kernel masks independently of firmware output."""
    matrix = {}

    def add(name, mask=0, offset=0, w=160, h=48, pad=0):
        soak = 1000 if name.startswith('soak.') else 0
        matrix[(name, w, h, offset, pad, soak)] = mask

    def aligned(name, mask, unaligned=0):
        add(name, mask)
        add(name, unaligned, offset=2)

    for bit, op in enumerate('and nand or nor xor xnor add sub rsub min max difference'.split()):
        for fmt in ('gray', 'rgb'):
            name = op + '.' + fmt
            if bit < 6 or fmt == 'rgb':
                aligned(name, 1 << bit)
            else:
                add(name)
            add('scalar.' + name)
    for op in ('convert', 'resize', 'transform'):
        aligned(op + '.gray.rgb', 1 << 12)
        aligned(op + '.rgb.gray', 1 << 13)
    for name in ('pack', 'pack.invert', 'pack.inplace'):
        aligned(name, 1 << 14)
    erode, dilate = 1 << 15, 1 << 16
    for suffix in ('.gray', '.gray.sparse'):
        aligned('erode' + suffix, erode)
        aligned('dilate' + suffix, dilate)
        for op in ('open', 'close', 'top_hat', 'black_hat'):
            aligned(op + suffix, erode | dilate, {'top_hat': dilate, 'black_hat': erode}.get(op, 0))
    aligned('edges.simple', erode)
    aligned('median', 1 << 17)
    for name in ('yuyv.gray', 'yvyu.gray'):
        aligned(name, 1 << 19)
    for name in ('yuyv.rgb yvyu.rgb invert.gray invert.rgb binary.gray binary.gray.invert '
                 'pack.multi median25 erode.rgb dilate.rgb open.rgb close.rgb top_hat.rgb black_hat.rgb '
                 'edges.canny gaussian gray.area').split():
        add(name)
    for name in ('fill.gray', 'fill.rgb', 'copy.rgb'):
        add(name, w=320, h=240)
    for w in (7, 159, 160, 319, 320, 321):
        add('pack.edge', 0 if w == 7 else 1 << 14, w=w, h=1 if w == 7 else 48, pad=17 if w == 319 else 0)
    for op, bit in zip(('xor', 'add', 'pack', 'median', 'erode'), (4, 6, 14, 17, 15)):
        add('soak.' + op, 1 << bit)
    return {tuple(map(str, key + (mask,))) for key, mask in matrix.items()}


def pack_counts(w, h, pitch, offset, aligned_only=False):
    blocks = []
    for y in range(h):
        prefix = (-(offset + y * pitch)) % 16
        if prefix and (aligned_only or offset % 16 or w < 64):
            continue
        blocks.append((w - prefix) // 16)
    return sum(n > 0 for n in blocks), sum(blocks)


def counters(row, aligned_only=False):
    mask, w, h, pad, offset = (int(row[k]) for k in ('expect', 'w', 'h', 'pad', 'offset'))
    if row['arm'] == '0' or not mask:
        return 0, 0, 0
    if mask < 4096:
        size = 2 if '.rgb' in row['name'] or row['name'] == 'soak.add' else 1
        calls, blocks = 1, w * h * size // 16
    elif mask in (4096, 8192, 1 << 19):
        calls, blocks = h, h * (w // 16)
    elif mask == 16384:
        calls, blocks = pack_counts(w, h, w + pad, offset, aligned_only)
    else:
        require(mask in (32768, 65536, 98304, 131072), row)
        calls = h * (2 if mask == 98304 else 1)
        blocks = calls * ((w - 17) // 16)
    n = 30 + int(row['soak'])
    return mask, calls * n, blocks * n


def validate_cases(lines, diagnostic, tables, run, aligned_only=False):
    end, = rows(lines, 'S3_OP_END', 1)
    expected = expected_cases()
    check(end, count=len(expected), failed=0, heap_ok=1)
    jpeg, = rows(lines, 'S3_JPEG', 1)
    check(jpeg, n=30, unsupported=1)
    tables.setdefault('jpeg', []).append(dict(run=run, **jpeg))
    arms = 2 if diagnostic else 1
    for idx, row in enumerate(rows(lines, 'S3_DECODE', 2 * arms)):
        check(row, n=30, ok=1, offset=2 * (idx // arms), arm=idx % arms)
        require(int(row['convert_rows']) in ((0, 1440) if diagnostic and idx == 1 else (0,)), row)
        tables.setdefault('decode', []).append(dict(run=run, **row))
    cases = rows(lines, 'S3_OP', arms * len(expected))
    for index, row in enumerate(cases):
        mask, hits, blocks = counters(row, aligned_only)
        check(row, arm=index % arms, n=30, status=0, exact=1, guard=1, dispatch=1, complete=1,
              delta_i=0, delta_p=0, mask=mask, hits=hits, blocks=blocks,
              soak=1000 if row['name'].startswith('soak.') else 0)
        require(0 < int(row['p50']) <= int(row['p95']) and int(row['stack_free']) > 0, row)
        tables.setdefault('measurements', []).append(dict(run=run, **row))
    keys = {tuple(row[k] for k in KEY) for row in cases}
    require(keys == expected, (run, keys ^ expected))
    end['min_stack_free'] = min(int(r['stack_free']) for r in cases)
    for field in ('wi', 'wp', 'peak_i', 'peak_p'):
        end['max_' + field] = max(int(r[field]) for r in cases)
    tables.setdefault('memory', []).append(dict(run=run, **end))
    return [cases[i::arms] for i in range(arms)]


def diagnostics(lines, tables, prefix=''):
    require(lines.count('VISION_LIBS_S3_CP3_PASS') == 1, 'admission')
    check(*rows(lines, 'CP3_AFFINITY', 1), before=2147483647, after=0, executing_core=0)
    check(*rows(lines, 'CP3_PIXEL_LAYOUTS', 1), gray_values=256, rgb565_values=65536, intervals=6,
          inverse=2, exact_alias='pass')
    check(*rows(lines, 'CP3_RGB565_LAYOUTS', 1), operations=6, vector_pixels=64, alias_cases=3)
    check(*rows(lines, 'CP3_MORPH_LAYOUTS', 1), operations=2, thresholds=10, vector_pixels=32)
    check(*rows(lines, 'CP3_MEDIAN_LAYOUTS', 1), rank=4, windows=3200)
    context = rows(lines, 'CP3_CONTEXT', 2)
    require({r['core'] for r in context} == {'0', '1'}, context)
    for r in context:
        check(r, preemptions=128, q_registers=8, sar_byte='pass')
    tables[prefix + 'context'] = context
    bench = rows(lines, 'CP3_BENCH', 14)
    require({(r['op'], r['backend']) for r in bench} ==
            {(op, arm) for op in 'AND NAND OR NOR XOR XNOR INVERT'.split() for arm in ('scalar', 'pie')}, bench)
    for r in bench:
        check(r, width=320, height=24, n=64, workspace=0)
    tables[prefix + 'kernel'] = bench
    dma = rows(lines, 'S3_GDMA_COPY', 6)
    require({(r['domain'], int(r['bytes']), r['backend']) for r in dma} ==
            {(domain, size, arm) for domain, size in [('sram', 16384), ('psram', 76800), ('psram', 153600)]
             for arm in ('memcpy', 'ahb_gdma')}, dma)
    for r in dma:
        check(r, n=32)
    tables[prefix + 'gdma'] = dma
    for tag, count in [('SW', 57), ('HELP', 14)]:
        check(*rows(lines, tag + '_END', 1), cases=count, failed=0)
        data = rows(lines, tag, count)
        controls = Path(__file__).resolve().parent.parent / 'vision_libs_p4_accel' / 'main'
        source = (controls / ('software.c' if tag == 'SW' else 'helpers.c')).read_text()
        expected = set(re.findall(r'\bX\((\w+)\)', source))
        require(len(expected) == count and {r['name'] for r in data} == expected, tag)
        for r in data:
            check(r, n=30, status=0, exact=1, guard=1, dispatch=1, ahit=0, bhit=0, amask=0, bmask=0, expect=0)
            require(r['oracle'] in ('1', '-1'), r)
            if tag == 'HELP':
                check(r, oracle=1, route='cpu', unit='ns', batch=64)
        tables[prefix + tag.lower()] = data


def summarize(group):
    a1, b1, b2, a2, _, pie = group[:6]
    result = {k: pie[k] for k in KEY + ['hash', 'hits', 'blocks', 'wi', 'wp']}
    for row in group:
        check(row, **{k: pie[k] for k in KEY + ['hash']})
    for q in ('p50', 'p95'):
        a = (int(a1[q]) + int(a2[q])) / 2
        b = (int(b1[q]) + int(b2[q])) / 2
        result.update({tag + '_' + q: row[q] for tag, row in
                       zip(('a1', 'b1', 'b2', 'a2', 'diag_c', 'diag_pie', 'b0', 'old_c', 'old_pie'), group)})
        result['a_' + q] = a
        result['b_' + q] = b
        result['gain_' + q] = round(100 * (a - b) / a, 3)
        for tag, first, second in [('a', a1, a2), ('b', b1, b2)]:
            pair = int(first[q]), int(second[q])
            result[tag + '_spread_' + q] = round(100 * (max(pair) / min(pair) - 1), 3)
    result['review'] = int(result['gain_p50'] < (10 if int(pie['mask']) else -5) or result['gain_p95'] < -5)
    return result


def check_config(args):
    def active(build):
        return {line for line in (args.builds / build / 'sdkconfig').read_text().splitlines()
                if line.startswith('CONFIG_')}
    a, b = active('A'), active(args.candidate)
    flags = {'CONFIG_ESP_VISION_LIBS_S3_' + name + '_PIE=y'
             for name in ['MEDIAN', 'MORPHOLOGY', 'BITWISE', 'PIXEL']}
    require(b - a == flags and not a - b and active(args.trace) == b, 'sdkconfig mismatch')
    require('CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE=y' not in b, 'unexpected inversion')
    for flag in ('CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y', 'CONFIG_ESP_MAIN_TASK_STACK_SIZE=32768',
                 'CONFIG_SPIRAM_MODE_OCT=y', 'CONFIG_ESP_TASK_WDT_EN=y'):
        require(flag in b, flag)


def probe_workspace(args, tables, build, original=False):
    lines = capture(args, build, 'N' + build, 'DX')
    data = rows(lines, 'S3_WORKSPACE', 64 if original else 96)
    expected = {(pool, i, op) for pool in range(2) for i in range(16) for op in ('median', 'open')}
    if not original:
        expected.update((pool, i, 'open') for pool in range(2) for i in range(16, 32))
    for r in data:
        pool, shape, mod = int(r['pool']), int(r['shape']), int(r['mod16'])
        expected.remove((pool, shape, r['op']))
        require(mod == 0 or (original and mod == 8), r)
        workspace = 480 if r['op'] == 'open' else 320
        check(r, n=30, exact=1, guard=1, dispatch=1, wi=0 if pool else workspace, wp=workspace if pool else 0,
              hits=0 if mod else 2880 if r['op'] == 'open' else 1440)
    tables['workspace_' + build] = data


def probe_decode(args, tables):
    lines = capture(args, 'DY', 'NDY', 'DY')
    data = rows(lines, 'S3_DECODE_ALIGN', 16)
    require({int(r['shape']) for r in data} == set(range(16)), 'DY')
    for r in data:
        mod = int(r['decoded'], 16) % 16
        check(r, n=30, exact=1, guard=1, dispatch=1, alloc=r['decoded'], mod16=mod,
              hits=0 if mod else 1440, aligned=0 if mod else 30)
    tables['decode_alignment'] = data


def probe_extra(args, tables):
    lines = capture(args, 'DE', 'NDE', 'DE')
    data = rows(lines, 'S3_EXTRA', 3)
    require({r['name'] for r in data} == {'draw_clear', 'image_decode', 'match_template'}, 'DE')
    for r in data:
        check(r, w=64, h=64, n=30, exact=1, guard=1, dispatch=1, oracle=1,
              ahit=0, bhit=0, amask=0, bmask=0, status=0)
    tables['extra'] = data


def probe_invert(args, tables):
    lines = capture(args, 'DI', 'NDI', 'DI')
    config = (args.builds / 'DI' / 'sdkconfig').read_text().splitlines()
    require('CONFIG_ESP_VISION_LIBS_S3_INVERT_PIE=y' in config, 'DI configuration')
    expected = {(name, 160, off) for name in ('invert.gray', 'invert.rgb') for off in (0, 2)}
    expected.update((name, w, 0) for name in ('pack.edge', 'pack.inplace') for w in (159, 319, 321))
    data = rows(lines, 'S3_INVERT', len(expected))
    for r in data:
        name, w, offset = r['name'], int(r['w']), int(r['offset'])
        expected.remove((name, w, offset))
        pack = name.startswith('pack.')
        calls, blocks = pack_counts(w, 48, w, offset) if pack else (1, 960 if name == 'invert.rgb' else 480)
        if offset:
            blocks -= 1
        check(r, h=48, n=100, exact=1, guard=1, dispatch=1, status=0, wi=0, wp=0,
              ahit=0, amask=0, ablocks=0, bhit=100 * calls,
              bmask=1 << (14 if pack else 18), bblocks=100 * blocks)
        require(int(r['stack_free']) > 0, r)
        for q in ('50', '95'):
            r['gain_p' + q] = round(100 * (1 - int(r['b' + q]) / int(r['a' + q])), 3)
    tables['invert'] = data


def probe_jpeg(args, tables):
    lines = capture(args, 'DJ', 'NDJ', 'DJ')
    engine, = rows(lines, 'S3_JPEG_ENGINE', 1)
    check(engine, unsupported=1, destroyed=1, sw=0, hits=0, mask=0, blocks=0)
    tables['jpeg_engine'] = [engine]
    keys = {(name, fmt, str(arm)) for name in ('jpeg_encode_into', 'jpeg_encoder_encode_into')
            for fmt in ('gray8', 'rgb565') for arm in range(2)}
    for tag in ('S3_JPEG_API', 'S3_JPEG_ERROR_CASES'):
        data = rows(lines, tag, 8)
        require({(r['name'], r['fmt'], r['arm']) for r in data} == keys, tag)
        for r in data:
            check(r, exact=1, guard=1, dispatch=1, hits=0, mask=0, blocks=0)
            if tag == 'S3_JPEG_API':
                check(r, w=160, h=48, n=30, sw=30)
                require(0 < int(r['p50']) <= int(r['p95']) and int(r['stack_free']) > 0, r)
            else:
                check(r, sw=3, short=3, zero=1, invalid=1)
        tables[tag[3:].lower()] = data
    for fmt in ('gray8', 'rgb565'):
        streams = {(r['size'], r['hash']) for r in tables['jpeg_api'] if r['fmt'] == fmt}
        require(len(streams) == 1, streams)
        if fmt == 'gray8':
            require(streams == {(r['size'], r['hash']) for r in tables['jpeg']}, streams)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ('runs', 'builds', 'output'):
        parser.add_argument('--' + name, type=Path, required=True)
    parser.add_argument('--candidate', default='B')
    parser.add_argument('--trace', default='D')
    parser.add_argument('--compare-original', action='store_true')
    parser.add_argument('--original-aligned-only', action='store_true',
                        help='original ND.log predates the shifted-row bitmap kernel')
    parser.add_argument('--workspace', metavar='DX')
    parser.add_argument('--previous-workspaces', nargs='+', default=[])
    parser.add_argument('--decode-alignment', action='store_true')
    parser.add_argument('--extra', action='store_true')
    parser.add_argument('--invert', action='store_true')
    parser.add_argument('--jpeg', action='store_true')
    args = parser.parse_args()
    require(not args.compare_original or (args.trace != 'D' and args.candidate != 'B'),
            'Original comparison requires separately named candidate and trace builds')
    require(not args.original_aligned_only or args.compare_original, 'Missing --compare-original')
    args.receipts = []
    check_config(args)
    tables = {}
    groups = []
    sequence = [('NA1', 'A'), ('NB1', args.candidate), ('NB2', args.candidate),
                ('NA2', 'A'), ('N' + args.trace, args.trace)]
    if args.compare_original:
        sequence.extend([('NB0', 'B'), ('ND', 'D')])
    for run, build in sequence:
        mode = run[1]
        lines = capture(args, build, run, mode)
        groups.extend(validate_cases(lines, mode == 'D', tables, run, run == 'ND' and args.original_aligned_only))
        if mode == 'D':
            diagnostics(lines, tables, 'old_' if run == 'ND' and args.compare_original else '')
    require(len({row['size'] for row in tables['jpeg']}) == 1, 'jpeg length')
    for tag in ('jpeg', 'decode'):
        require(len({r['hash'] for r in tables[tag]}) == 1, tag)
    tables['native'] = [summarize(group) for group in zip(*groups)]
    if args.workspace:
        probe_workspace(args, tables, args.workspace)
    for build in args.previous_workspaces:
        probe_workspace(args, tables, build, original=True)
    if args.decode_alignment:
        probe_decode(args, tables)
    if args.jpeg:
        probe_jpeg(args, tables)
    if args.invert:
        probe_invert(args, tables)
    if args.extra:
        probe_extra(args, tables)
    tables['receipts'] = args.receipts
    args.output.mkdir(parents=True, exist_ok=True)
    for name, records in tables.items():
        with (args.output / (name + '.csv')).open('w', newline='') as f:
            writer = csv.DictWriter(f, fieldnames=records[0])
            writer.writeheader()
            writer.writerows(records)
    for r in tables['native']:
        if r['review']:
            print('REVIEW', *(r[k] for k in ('name', 'w', 'offset', 'hits', 'gain_p50', 'gain_p95')))
    for tag in ('sw', 'help', 'extra'):
        for row in tables.get(tag, []):
            if any(int(row['b' + q]) > 1.05 * int(row['a' + q]) for q in ('50', '95')):
                print('CPU_TIMING', tag, row['name'], *(row[k] for k in ('a50', 'b50', 'a95', 'b95')))
    expected = expected_cases()
    hits = sum(row[-1] != '0' for row in expected)
    print(f'Validated {len(expected)} cases, {hits} CP3 hits, {len(expected) - hits} CPU paths, '
          '57 SW, 14 HELP, both cores, 14 kernel and 6 DMA measurements.')


if __name__ == '__main__':
    main()
