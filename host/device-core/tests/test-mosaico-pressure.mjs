// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import test from 'node:test'
import { validateF3, validateVideo } from './mosaico-pressure.mjs'

function data() {
  const rows = [
    { event: 'media_start', hostMs: 1000 },
    ...Array.from({ length: 18 }, (_, i) => ({ event: 'window', frames: i + 100, uvc: i + 20, inference: i + 10,
      jpeg: i + 1, lcd: i + 15, heaps: { psram: [2048, 1024] } })),
    ...Array.from({ length: 5 }, () => ({ event: 'model_loaded' })),
    ...Array.from({ length: 4 }, () => ({ event: 'model_reopened' })),
    { event: 'touch', corner: 'top-left', x: 40, y: 50 },
    { event: 'touch', corner: 'top-right', x: 400, y: 50 },
    { event: 'touch', corner: 'bottom-right', x: 400, y: 410 },
    { event: 'touch', corner: 'bottom-left', x: 40, y: 410 },
    { event: 'media_done', elapsed: 190000, hostMs: 191000, frames: 3000, corners: 4 },
    ...['baseline', 'pressured', 'recovered'].map((phase, i) => ({ event: 'camera_sample', phase, frames: 36,
      elapsed: i === 1 ? 2850 : 1450, heaps: { psram: [2048, 1024] } })),
    { event: 'pressure_done', heldBytes: 4 * 1024 * 1024 },
    { event: 'released' }, { event: 'released' },
  ]
  const timeline = [
    { phase: 'pressured', log: '[esp-vision] camera init retry 1/2: stage=init_buffers ret=257 capture_buffers=2' },
    { phase: 'pressured', log: '[esp-vision] camera init retry 2/2: stage=start_stream ret=257 capture_buffers=1' },
  ]
  const control = Array.from({ length: 18 }, (_, i) => ({ ms: i * 10000 }))
  const video = { total: 1720, startedAt: 1002, endedAt: 181002, hostElapsedMs: 180000 }
  return { rows, control, video, timeline }
}

function verify({ rows, control, video, timeline }) {
  return validateF3(rows, control, video, timeline, 4 * 1024 * 1024)
}

test('F3 receipt validator recognizes all subchecks in synthetic test data', () => {
  const receipt = verify(data())
  assert.equal(receipt.windows.length, 18)
  assert.equal(receipt.touches.length, 4)
  assert.equal(receipt.samples.length, 3)
})

test('F3 receipt validator rejects absent physical touch and false board or decoder coverage', () => {
  const missing = data()
  missing.rows = missing.rows.filter(row => row.corner !== 'bottom-left')
  assert.throws(() => verify(missing), /Physical touch/)
  const wrongCorner = data()
  wrongCorner.rows.find(row => row.corner === 'top-left').x = 450
  assert.throws(() => verify(wrongCorner), /outside the prompted corner/)
  const separateDecode = data()
  separateDecode.video.startedAt = 0
  assert.throws(() => verify(separateDecode), /full concurrent media window/)
  const noControl = data()
  noControl.control = []
  assert.throws(() => verify(noControl), /Control RPC/)
})

test('F3 requires observed DVP retry sequence and post-pressure recovery', () => {
  const lackingRetry = data()
  lackingRetry.timeline.pop()
  assert.throws(() => verify(lackingRetry), /DVP fallback/)
  const noisyRecovery = data()
  noisyRecovery.timeline.push({ ...noisyRecovery.timeline[0], phase: 'recovered' })
  assert.throws(() => verify(noisyRecovery), /DVP fallback/)
  const noRecovery = data()
  noRecovery.rows.find(row => row.phase === 'recovered').elapsed = 2900
  assert.throws(() => verify(noRecovery), /throughput did not recover/)
})

test('F3 Linux video check requires geometry, consistent progress and advancing decoded PTS', () => {
  const progress = 'frame=0\nprogress=continue\nframe=8\nprogress=continue\nframe=8\nprogress=continue\n'
    + 'frame=18\nprogress=end\n'
  const frames = Array.from({ length: 18 }, (_, i) => `0,${i},${i},1,2,hash\n`).join('')
  const framemd5 = '#dimensions 0: 240x320\n#tb 0: 1/10\n' + frames
  assert.equal(validateVideo(progress, framemd5, 1.8).total, 18)
  assert.throws(() => validateVideo(progress, framemd5.replace('240x320', '320x240'), 1.8), /240×320/)
  assert.throws(() => validateVideo(progress.replace('frame=8\nprogress=continue\nframe=8', 'frame=8\nprogress=continue\nframe=7'), framemd5, 1.8), /inconsistent FFmpeg/)
  assert.throws(() => validateVideo(progress, framemd5.replace('0,10,10,1,2,hash', '0,10,9,1,2,hash'), 1.8), /non-monotonic/)
  assert.throws(() => validateVideo(progress, framemd5, 20), /incomplete window/)
  assert.throws(() => validateVideo(progress, framemd5 + '0,0,0,1,2,hash\n', 1.8), /inconsistent decoder totals/)
})
