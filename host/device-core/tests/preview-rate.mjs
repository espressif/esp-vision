// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0

// Two 10 s runs per profile on P4X-EYE, IDF 5.5.6. Keep uncalibrated
// combinations visible without borrowing a different camera's frame rate.
const profiles = new Map([
  ['ESP32_P4X_EYE/usb/VGA/0', { fps: 21.44, bytes: 29000 }],
  ['ESP32_P4X_EYE/usj/VGA/0', { fps: 6.01, bytes: 30000 }],
  ['ESP32_P4X_EYE/usb/VGA/1', { fps: 20.80, bytes: 29800 }],
  ['ESP32_P4X_EYE/usb/QVGA/1', { fps: 24.61, bytes: 9600 }],
])

// Samples start with the monotonic callback time in ms and JPEG byte count.
// A fixed denominator includes stalls even when callbacks stop altogether.
export function previewRate({ identity, role, mode, bound, samples, pixformat = 'RGB565' }) {
  const profile = [identity.board, role, mode, bound].join('/')
  const baseline = pixformat === 'RGB565' ? profiles.get(profile) : undefined
  const counts = [0, 0, 0, 0]
  let bytes = 0, previous = -Infinity
  for (const [time, length] of samples) {
    if (!Number.isFinite(time) || time < previous || !Number.isSafeInteger(length) || length <= 0) throw new Error('Invalid preview sample')
    previous = time
    const index = Math.floor((time - samples[0][0] - 1000) / 2000)
    if (index < 0 || index >= counts.length) continue
    counts[index]++
    bytes += length
  }
  const received = counts.reduce((sum, count) => sum + count, 0)
  const meanBytes = received ? Math.round(bytes / received) : 0
  const fps = received / 8
  // Allow 30% variation and compensate for larger compressed frames without
  // requiring faster rates on small frames (e.g. USJ's 100 ms limiter).
  const minimum = baseline ? Number((baseline.fps * 0.7 * Math.min(1, baseline.bytes / (meanBytes || 1))).toFixed(3)) : null
  const windowFps = counts.map(count => count / 2)
  const stalled = counts.includes(0)
  const regression = baseline && (fps < minimum || windowFps.filter(rate => rate < minimum).length >= 2)
  return { profile, pixformat, baseline, minimum, received, meanBytes, fps, windowFps,
    verdict: stalled ? 'stalled' : !baseline ? 'unprofiled' : regression ? 'regression' : 'pass' }
}

export async function measurePreview(device, role, run, signal, { mode, pixformat, bound = '0', now = () => performance.now() } = {}) {
  // Check calibrated sizes even if the sensor silently falls back. For other
  // modes the same fixture reports the configured dimensions after the run.
  const expected = { VGA: [640, 480], QVGA: [320, 240] }[mode]
  const { identity, runtime } = await device.inspect({ fields: ['identity', 'runtime'], signal })
  const events = []
  let unexpected = 0
  const unsubscribe = device.on('preview', ({ metadata, data, mimeType }) => {
    if (metadata?.route !== role || mimeType !== 'image/jpeg' || !data?.length) {
      unexpected++
      return
    }
    events.push([now(), data.length, metadata.width, metadata.height])
  })
  let counters
  try {
    counters = await run()
  } finally {
    unsubscribe()
  }
  const { runtime: after } = await device.inspect({ fields: ['runtime'], signal })
  const invalid = after.parser.invalidImageFrames - runtime.parser.invalidImageFrames
  const [width, height] = expected ?? [counters.width, counters.height]
  const samples = events.filter(([, , w, h]) => w === width && h === height)
  unexpected += events.length - samples.length
  const result = previewRate({ identity, role, mode, bound, samples, pixformat })
  if (!(width > 0 && height > 0) || unexpected || invalid !== 0 ||
      !(counters.elapsedMs >= 10000) || !(counters.flushed >= samples.length)) {
    result.verdict = 'invalid'
  }
  return { ...counters, ...result, callbacks: samples.length, unexpected, invalid }
}
