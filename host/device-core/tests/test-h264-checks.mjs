// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import { spawnSync } from 'node:child_process'
import test from 'node:test'
import { createHash } from 'node:crypto'
import { parseArgs } from './hardware-check.mjs'
import { decodeH264, parseH264Fixture } from './h264-checks.mjs'

test('H.264 checks are available by name without expanding the standard suite', () => {
  const transport = ['--serial', '/dev/ttyACM0', '--role', 'usj']
  assert.deepEqual(parseArgs([...transport, '--checks', 'h264_color_replay,h264_reopen']).checks,
    ['h264_color_replay', 'h264_reopen'])
  assert.ok(!parseArgs([...transport, '--checks', 'all']).checks.includes('h264_color_replay'))
})

test('H.264 transport checks reject stale, corrupt and reordered stream fragments', () => {
  const bytes = Buffer.from('fixture')
  const report = {
    nonce: 'fresh', bytes: bytes.length, sha256: createHash('sha256').update(bytes).digest('hex'),
    frames: [{ index: 0, keyframe: true, bytes: bytes.length, elapsedUs: 500, input: [] }],
  }
  const build = (offset = 0, changes = {}, encoded = bytes.toString('base64')) => [
    'EV_H264_META ' + JSON.stringify({ ...report, ...changes }),
    'EV_H264_PART ' + offset + ' ' + encoded,
    'EV_H264_DONE {"nonce":"fresh","psramBefore":500000,"psramAfter":500000}',
  ].join('\n')
  for (const output of [
    build(1), build(0, { nonce: 'stale' }), build(0, { sha256: "incorrect" }), build(0, {}, 'Zg'),
    build().replace('EV_H264_DONE', 'EV_LOST'), build().replace('EV_H264_DONE', 'EV_H264_PART 0 Zg==\nEV_H264_DONE'),
  ]) assert.throws(() => parseH264Fixture(output, 'fresh', 1), { code: 'H264_REPORT_INVALID' })
  assert.throws(() => parseH264Fixture(build(), 'fresh', 1), { code: 'H264_INPUT_MISMATCH' })
})

const fd = spawnSync('ffmpeg', ['-hide_banner', '-encoders'], { encoding: 'utf8', timeout: 5000 })
const probe = spawnSync('ffprobe', ['-version'], { stdio: 'ignore', timeout: 5000 })
const hasDecoderFixture = fd.status === 0 && /\blibx264\b/.test(fd.stdout) && probe.status === 0

test('H.264 host decoder measures color and requires the expected frame count and geometry', {
  skip: !hasDecoderFixture && 'ffmpeg with libx264 and ffprobe are required',
}, async () => {
  for (const [color, magentaFrames] of [['black', []], ['magenta', [0, 1]]]) {
    const clip = spawnSync('ffmpeg', ['-nostdin', '-v', 'error', '-f', 'lavfi', '-i', `color=c=${color}:s=320x240:r=30`,
      '-frames:v', '2', '-c:v', 'libx264', '-threads', '1', '-g', '15', '-bf', '0', '-f', 'h264', 'pipe:1'], { timeout: 10000 })
    assert.equal(clip.status, 0, clip.stderr.toString())
    const decoded = await decodeH264(clip.stdout, 2)
    assert.deepEqual(decoded.magentaFrames, magentaFrames)
    assert.deepEqual(decoded.keyframes, [0])
    await assert.rejects(decodeH264(clip.stdout, 3), { code: 'H264_FRAME_MISMATCH' })
  }
})
