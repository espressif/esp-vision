// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import test from 'node:test'
import assert from 'node:assert/strict'
import { measurePreview, previewRate } from './preview-rate.mjs'
import { checkHardware, parseArgs } from './hardware-check.mjs'

const identity = { board: 'ESP32_P4X_EYE' }
const samplesAt = (fps, bytes = 29000) =>
  Array.from({ length: fps * 10 }, (_, i) => [200 + 1000 * i / fps, bytes])
const measure = (fps, options) => previewRate({ identity, mode: 'VGA', bound: '0', role: 'usb', samples: samplesAt(fps), ...options })

test('VGA distinguishes CDC, rate-limited USJ, concurrent UVC and other cameras', () => {
  assert.equal(measure(21).verdict, 'pass')
  assert.equal(measure(4).verdict, 'regression')
  assert.equal(measure(6).verdict, 'regression')
  assert.equal(measure(6, { role: 'usj' }).verdict, 'pass')
  assert.equal(measure(2, { role: 'usj' }).verdict, 'regression')
  assert.equal(measure(20, { bound: '1' }).baseline.fps, 20.8)
  assert.equal(measure(20, { mode: 'QVGA', bound: '1' }).baseline.fps, 24.61)
  assert.equal(measure(6, { mode: 'QVGA' }).verdict, 'unprofiled')
  assert.equal(measure(6, { pixformat: 'GRAYSCALE' }).verdict, 'unprofiled')
  assert.equal(measure(6, { identity: { board: 'ESP32_P4X_VISION' } }).verdict, 'unprofiled')
  assert.equal(measure(10, { samples: samplesAt(10, 58000) }).verdict, 'pass')
})

test('fixed windows exclude warmup and drain, preserve stalls and flag sustained slowdowns', () => {
  const result = measure(20)
  assert.equal(result.received, 160)
  assert.deepEqual(result.windowFps, [20, 20, 20, 20])
  assert.equal(measure(0).verdict, 'stalled')
  assert.equal(measure(20, { samples: samplesAt(20).slice(0, 135) }).verdict, 'stalled')
  const samples = samplesAt(24).filter(([ms], i) => ms < 5200 || i % 2 === 0)
  const slow = measure(24, { samples })
  assert.equal(slow.fps, 18)
  assert.equal(slow.verdict, 'regression')
  assert.throws(() => measure(1, { samples: [[100, 1], [90, 1]] }))
})

test('public preview handler rejects route/size mismatches and parser errors, always unsubscribes', async () => {
  let listener, invalid = 0, clock = 0
  const device = {
    async inspect() { return { identity, runtime: { parser: { invalidImageFrames: invalid } } } },
    on(event, handler) {
      assert.equal(event, 'preview')
      listener = handler
      return () => { listener = null }
    },
  }
  for (const fault of ['none', 'size', 'role', 'invalid', 'short']) {
    const result = await measurePreview(device, 'usb', async () => {
      for (const [time, length] of samplesAt(21)) {
        clock = time
        listener({ mimeType: 'image/jpeg', data: { length }, metadata: {
          width: fault === 'size' ? 320 : 640, height: 480, route: fault === 'role' ? 'usj' : 'usb',
        } })
      }
      if (fault === 'invalid') invalid++
      return { flushed: 220, elapsedMs: fault === 'short' ? 9500 : 10001 }
    }, undefined, { mode: 'VGA', now: () => clock })
    assert.equal(result.verdict, fault === 'none' ? 'pass' : 'invalid')
    assert.equal(listener, null)
  }
  await assert.rejects(measurePreview(device, 'usb', async () => { throw new Error('cancelled') }), /cancelled/)
  assert.equal(listener, null)
})

test('timed preview validates arbitrary sensor sizes against the fixture without assuming QVGA', async () => {
  let listener, clock
  const device = {
    async inspect() { return { identity, runtime: { parser: { invalidImageFrames: 0 } } } },
    on(event, handler) { listener = handler; return () => { listener = null } },
  }
  for (const width of [160, 320]) {
    const result = await measurePreview(device, 'usb', async () => {
      for (const [time, length] of samplesAt(15)) {
        clock = time
        listener({ mimeType: 'image/jpeg', data: { length }, metadata: { width, height: 120, route: 'usb' } })
      }
      return { flushed: 150, elapsedMs: 10000, width: 160, height: 120 }
    }, undefined, { mode: 'QQVGA', now: () => clock })
    assert.equal(result.profile, 'ESP32_P4X_EYE/usb/QQVGA/0')
    assert.equal(result.verdict, width === 160 ? 'unprofiled' : 'invalid')
    assert.equal(listener, null)
  }
})

test('preview timing guards check selection, size, transport and identity before running Python', async () => {
  const args = ['--checks', 'preview', '--preview-rate', 'QVGA']
  assert.equal(parseArgs(['--serial', 'test', ...args]).previewRate, 'QVGA')
  assert.throws(() => parseArgs(['--serial', 'test', '--checks', 'camera', '--preview-rate', 'VGA']), { code: 'ARGUMENT' })
  assert.throws(() => parseArgs(['--serial', 'test', '--checks', 'preview', '--preview-rate', 'VGA;']), { code: 'ARGUMENT' })
  assert.throws(() => parseArgs(['--serial', 'test', '--role', 'uart', ...args]), { code: 'ARGUMENT' })
  assert.throws(() => parseArgs(['--tcp', 'test', ...args]), { code: 'ARGUMENT' })
  const options = parseArgs(['--serial', 'test', ...args, '--expect-device-id', 'target'])
  const device = { async connect(options) { assert.equal(options.probeRepl, false) }, async disconnect() {}, async inspect() { return { identity: { deviceId: 'other' } } } }
  await assert.rejects(checkHardware(options, { device }), { code: 'DEVICE_MISMATCH' })
})
