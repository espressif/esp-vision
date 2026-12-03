// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import { createHash, randomBytes } from 'node:crypto'
import { execFile } from 'node:child_process'
import { mkdir, readFile, realpath, writeFile } from 'node:fs/promises'
import { basename, dirname, join, resolve } from 'node:path'
import { setTimeout as sleep } from 'node:timers/promises'
import { fileURLToPath } from 'node:url'
import { parseArgs } from 'node:util'
import { createDevice } from '../src/index.js'
import { serialTransport } from '../src/node.js'
import { evReplExecInputBytes, EV_REPL_INPUT_MAX_BYTES } from '../src/evrepl.js'
import { saveJpeg } from './device-checks.mjs'
import { loadFixture } from './fixture-loader.mjs'

const MARKER = 'EV_MOSAICO '
const CORNERS = ['top-left', 'top-right', 'bottom-right', 'bottom-left']
const MEDIA_MS = 180000
const hash = bytes => createHash('sha256').update(bytes).digest('hex')
function requireCondition(condition, reason) { if (!condition) throw new Error(reason) }

async function usbDevice(className, endpoint) {
  const device = await realpath(`/sys/class/${className}/${basename(await realpath(endpoint))}/device`)
  for (let parent = device; parent.startsWith('/sys/devices/'); parent = dirname(parent)) {
    try {
      const values = await Promise.all(['busnum', 'devnum', 'devpath', 'idVendor', 'idProduct']
        .map(field => readFile(join(parent, field), 'utf8').then(value => value.trim())))
      return { parent, bus: values[0], address: values[1], path: values[2], vid: values[3], pid: values[4] }
    } catch (error) {
      if (error.code !== 'ENOENT') throw error
    }
  }
  throw new Error(`No USB device identity for ${endpoint}`)
}

async function usbPair(port, video) {
  const [serial, v4l] = await Promise.all([usbDevice('tty', port), usbDevice('video4linux', video)])
  requireCondition(serial.parent === v4l.parent, 'CDC and UVC do not belong to the same USB device')
  requireCondition(/^\d+$/.test(serial.path), 'Use a direct USB root port for Mosaico acceptance')
  return serial
}

function ffmpeg(args, signal) {
  return new Promise((done, fail) => {
    execFile('ffmpeg', args, { signal, timeout: MEDIA_MS + 15000, maxBuffer: 512 * 1024 }, (error, stdout, stderr) => {
      if (error || stderr.trim()) fail(Error(`UVC decoding failed: ${stderr.trim() || error.message}`))
      else done(stdout)
    })
  })
}

export function validateVideo(progress, framemd5, durationSeconds = MEDIA_MS / 1000) {
  const rows = framemd5.split('\n').filter(line => /^\s*0,/.test(line)).map(line => line.split(','))
  const total = rows.length
  const counts = [...progress.matchAll(/^frame=(\d+)\s*$/gm)].map(row => Number(row[1]))
  const timeBase = /^#tb 0: (\d+)\/(\d+)$/m.exec(framemd5)
  requireCondition(/^#dimensions 0: 240x320$/m.test(framemd5) && total > 0 && counts.at(-1) === total
    && timeBase && Number(timeBase[1]) > 0 && Number(timeBase[2]) > 0,
  'Missing decoded 240×320 frames or inconsistent decoder totals')
  // The progress sampler can report zero initially and repeat a pipeline count.
  // Use decoded presentation timestamps to detect real gaps between frames.
  requireCondition(counts.length > 1 && counts.every((count, index) => count >= (counts[index - 1] ?? 0))
    && progress.includes('progress=end'), 'Missing or inconsistent FFmpeg progress')
  const tick = Number(timeBase[1]) / Number(timeBase[2])
  const pts = rows.map(row => Number(row[2]) * tick)
  const largestGapSeconds = pts.reduce((max, value, index) => {
    if (index === 0) return max
    const gap = value - pts[index - 1]
    requireCondition(gap > 0, 'Repeated or non-monotonic decoded presentation timestamp')
    return Math.max(max, gap)
  }, 0)
  const decodedSeconds = pts.at(-1) - pts[0] + Number(rows.at(-1)[3]) * tick
  requireCondition(largestGapSeconds <= 4 && decodedSeconds >= durationSeconds - 1,
    'Decoded presentation timestamps show a stall or an incomplete window')
  return { total, decodedSeconds, largestGapSeconds, decodedCounts: counts }
}

export function validateF3(events, control, video, timeline, pressureBytes) {
  const by = name => events.filter(row => row.event === name)
  const exactlyOne = name => {
    const rows = by(name)
    requireCondition(rows.length === 1, `Missing or repeated ${name} event`)
    return rows[0]
  }
  const finish = exactlyOne('media_done')
  exactlyOne('media_start')
  const windows = by('window')
  requireCondition(finish.elapsed >= MEDIA_MS && windows.length >= 17, 'Incomplete media workload')
  requireCondition(windows.every((row, index) => row.frames > (windows[index - 1]?.frames ?? 0)
    && row.uvc > (windows[index - 1]?.uvc ?? 0) && row.inference > (windows[index - 1]?.inference ?? 0)
    && row.lcd > (windows[index - 1]?.lcd ?? 0) && row.jpeg > (windows[index - 1]?.jpeg ?? 0)
    && row.heaps?.psram?.[1] > 0), 'Missing progress, heap sample or work in a media window')
  requireCondition(by('model_loaded').length >= 4 && by('model_reopened').length >= 3,
    'Missing successful model reload and inference after screenshot or during media')
  requireCondition(control.length >= 15 && video.total > 0, 'Control RPCs or host UVC decode are incomplete')
  requireCondition(video.hostElapsedMs >= MEDIA_MS - 1000 && video.startedAt >= exactlyOne('media_start').hostMs
    && video.endedAt <= finish.hostMs + 1000, 'Host decode did not overlap the full concurrent media window')
  const touches = by('touch')
  requireCondition(touches.map(row => row.corner).join(',') === CORNERS.join(',') && finish.corners === CORNERS.length,
    'Physical touch not verified in each corner')
  for (const [index, point] of touches.entries()) {
    const x0 = index === 0 || index === 3 ? 0 : 360
    const y0 = index < 2 ? 0 : 360
    requireCondition(point.x >= x0 && point.x < x0 + 120 && point.y >= y0 && point.y < y0 + 120, 'Touch outside the prompted corner')
  }
  const samples = by('camera_sample')
  requireCondition(samples.map(row => row.phase).join(',') === 'baseline,pressured,recovered'
    && samples.every(row => row.frames === 36 && row.elapsed > 0 && row.heaps?.psram?.[1] > 0),
  'Expected three successful 36-frame DVP samples')
  const [baseline, pressured, recovered] = samples.map(row => row.elapsed)
  requireCondition(recovered <= baseline * 1.33 && recovered < pressured, 'DVP throughput did not recover')
  const retries = phase => timeline.filter(row => row.phase === phase)
    .map(row => /camera init retry .* ret=257 capture_buffers=([12])\s*$/.exec(row.log)?.[1]).filter(Boolean)
  requireCondition(retries('pressured').join(',') === '2,1'
    && !retries('baseline').length && !retries('recovered').length, 'Driver did not show the expected 3→2→1 DVP fallback and recovery')
  requireCondition(exactlyOne('pressure_done').heldBytes === pressureBytes && by('released').length >= 2, 'Missing pressure or cleanup receipt')
  return { windows, frames: finish.frames, touches, video, control, samples, pressureBytes }
}

async function main(argv) {
  const args = parseArgs({ args: argv, options: {
    port: { type: 'string' }, video: { type: 'string' }, app: { type: 'string' }, artifact: { type: 'string' },
    'model-device-path': { type: 'string' }, 'model-sha256': { type: 'string' }, output: { type: 'string' },
    'pressure-mib': { type: 'string', default: '4' }, help: { type: 'boolean' },
  } }).values
  if (args.help) {
    console.log('Usage: node host/device-core/tests/mosaico-pressure.mjs --port CDC --video V4L2 --app APP.bin --artifact BUILD.json --model-device-path /flash/FACE.espdl --model-sha256 HEX --output NEW_DIR [--pressure-mib 4]')
    return
  }
  const port = args.port, videoPath = args.video, model = args['model-device-path'], modelSha = args['model-sha256']
  const pressureMiB = Number(args['pressure-mib'])
  requireCondition(process.platform === 'linux' && port && videoPath && args.app && args.artifact && args.output,
    'Select a Linux CDC/UVC pair, candidate app, artifact receipt and fresh output directory')
  requireCondition(/^\/flash\/[\w./-]{1,120}\.espdl$/.test(model ?? '') && !model.split('/').includes('..')
    && /^[a-f0-9]{64}$/.test(modelSha ?? ''), 'Provide the exact SHA-256 of a resident /flash ESPDet model')
  requireCondition(Number.isInteger(pressureMiB) && pressureMiB >= 1 && pressureMiB <= 8, 'The DVP test holds 1 to 8 MiB')
  const pressureBytes = pressureMiB * 1024 * 1024
  const [app, artifactText, usb] = await Promise.all([readFile(args.app), readFile(args.artifact, 'utf8'), usbPair(port, videoPath)])
  const artifact = JSON.parse(artifactText)
  requireCondition(artifact.board === 'ESP32_S31_MOSAICO' && /^[a-f0-9]{40}$/.test(artifact.sourceCommit)
    && artifact.appSha256 === hash(app) && artifact.firmwareVersion && app.length > 0 && app.length <= 7 * 1024 * 1024,
  'Candidate artifact identity, size or digest does not match the ordinary factory app')
  const out = resolve(args.output)
  await mkdir(out)
  const abort = new AbortController()
  const stop = () => abort.abort(Error('Mosaico acceptance interrupted'))
  process.once('SIGINT', stop)
  process.once('SIGTERM', stop)
  const signal = AbortSignal.any([abort.signal, AbortSignal.timeout(320000)])
  const device = createDevice({ transport: serialTransport({ serial: port }) })
  const events = [], timeline = [], control = [], progress = []
  let parseError, outputTail = '', phase, fixtureLoaded = false, touchedDevice = false, active = [], diagBefore
  const unsubscribe = [
    device.on('python.output', text => {
      outputTail += text
      const complete = outputTail.split('\n')
      outputTail = complete.pop()
      for (const line of complete) {
        if (!line.startsWith(MARKER)) continue
        try {
          const row = JSON.parse(line.slice(MARKER.length))
          row.hostMs = Date.now()
          events.push(row)
          if (row.event === 'camera_probe') phase = row.phase
          if (row.event === 'camera_sample') phase = undefined
          if (row.event === 'touch_prompt') console.error(`Tap and release ${row.corner} on the physical 480×480 LCD`)
        } catch (error) { parseError = error }
      }
    }),
    device.on('log', text => {
      for (const line of text.split('\n')) if (line.trim()) timeline.push({ phase, log: line.trim() })
    }),
  ]
  let inputLimit = EV_REPL_INPUT_MAX_BYTES
  const nonce = randomBytes(8).toString('hex')
  const namespace = `_evmosaico_${nonce}`
  const execute = async (source, timeout = 10000, currentSignal = signal) => {
    requireCondition(evReplExecInputBytes(source) <= inputLimit, 'Fixture command exceeds the negotiated REPL limit')
    const result = await device.python.execute({ source, timeout, maxOutputChars: 160000, signal: currentSignal })
    requireCondition(result.ok && !result.outputTruncated, 'Device execution did not return complete output')
    if (parseError) throw parseError
    return result.output
  }
  const call = (functionName, parameters = [], timeout, currentSignal) => execute(
    `${namespace}['${functionName}'](${parameters.map(value => JSON.stringify(value)).join(',')})`, timeout, currentSignal)
  const diagnostics = async () => (await device.inspect({ fields: ['runtime'], signal })).runtime
  let testError, cleanupError, result
  try {
    await writeFile(join(out, 'artifact.json'), artifactText)
    await ffmpeg(['-version'], signal)
    const before = await device.connect({ role: 'usb', timeout: 20000, signal })
    requireCondition(before.identity.board === artifact.board && before.identity.firmwareVersion === artifact.firmwareVersion
      && before.runtime.vmReady && before.runtime.vmEpoch > 0, 'Unexpected Mosaico firmware identity or unavailable VM')
    diagBefore = before.runtime
    const advertised = before.capabilities.limits.replInputMax
    requireCondition(Number.isInteger(advertised) && advertised > 0, 'Missing negotiated REPL limit')
    inputLimit = Math.min(inputLimit, advertised)
    const fixture = await readFile(new URL('./fixtures/mosaico-pressure.py', import.meta.url), 'utf8')
    fixtureLoaded = true
    await loadFixture(fixture, { namespace, nonce, inputLimit, execute, signal, report: row => progress.push(row),
      entryPoints: ['hash_inputs', 'prepare', 'reload_model', 'run_media', 'run_pressure', 'cleanup'] })
    await call('hash_inputs', [model, app.length], 30000)
    const input = events.find(row => row.event === 'inputs')
    requireCondition(input?.app === artifact.appSha256 && input?.model === modelSha && input?.offset === 0x10000,
      'Running app or resident model digest differs from the requested input')

    touchedDevice = true
    await call('prepare', [model], 30000)
    requireCondition(events.some(row => row.event === 'media_ready'), 'Camera, LCD, model and touch did not initialize')
    const screen = await saveJpeg(await device.capture({ source: 'screen', format: 'jpeg', quality: 55, timeout: 10000, signal }),
      join(out, 'lcd.jpg'))
    requireCondition(screen.width === 480 && screen.height === 480, 'Unexpected LCD screenshot size')
    await call('reload_model', [], 30000)
    requireCondition(events.some(row => row.event === 'model_reopened'), 'Model did not infer after the LCD screenshot')

    const media = call('run_media', [], 220000)
    active = [media]
    const ready = (async () => {
      while (!events.some(row => row.event === 'media_start')) await sleep(50, undefined, { signal })
    })()
    await Promise.race([ready, media.then(() => { throw new Error('Media finished before host decoding started') })])
    const finished = new AbortController()
    const monitoring = (async () => {
      const monitorSignal = AbortSignal.any([signal, finished.signal])
      try {
        while (!monitorSignal.aborted) {
          const usbNow = await usbPair(port, videoPath)
          requireCondition(JSON.stringify(usbNow) === JSON.stringify(usb), 'CDC or UVC re-enumerated during the media test')
          const { storage, runtime } = await device.inspect({ fields: ['storage', 'runtime'], signal: monitorSignal, timeout: 5000 })
          requireCondition(runtime.vmEpoch === diagBefore.vmEpoch && Object.keys(storage).length > 0, 'Media VM or concurrent control RPC failed')
          control.push({ ms: Date.now(), vmEpoch: runtime.vmEpoch, volumes: Object.keys(storage) })
          await sleep(10000, undefined, { signal: monitorSignal })
        }
      } catch (error) {
        if (!finished.signal.aborted || signal.aborted) throw error
      }
    })()
    const md5Path = join(out, 'uvc.framemd5')
    const decoderStartedAt = Date.now()
    const decoder = ffmpeg([
      '-nostdin', '-hide_banner', '-loglevel', 'error', '-xerror', '-n', '-stats_period', '10', '-progress', 'pipe:1',
      '-f', 'v4l2', '-input_format', 'mjpeg', '-video_size', '240x320', '-framerate', '10', '-i', videoPath,
      '-map', '0:v:0', '-threads', '1', '-fps_mode', 'passthrough', '-enc_time_base', '1:1000000',
      '-t', '180', '-f', 'framemd5', md5Path,
    ], signal).then(output => ({ output, endedAt: Date.now() })).finally(() => finished.abort())
    active = [media, decoder, monitoring]
    const [, decoded] = await Promise.all(active)
    await writeFile(join(out, 'uvc-progress.log'), decoded.output)
    const video = { ...validateVideo(decoded.output, await readFile(md5Path, 'utf8')),
      startedAt: decoderStartedAt, endedAt: decoded.endedAt, hostElapsedMs: decoded.endedAt - decoderStartedAt }
    requireCondition(JSON.stringify(await usbPair(port, videoPath)) === JSON.stringify(usb), 'USB identity changed during the media test')
    await call('cleanup')
    await call('run_pressure', [pressureBytes], 65000)
    await call('cleanup')

    const after = await diagnostics()
    requireCondition(after.vmEpoch === diagBefore.vmEpoch && ['droppedFrames', 'incompleteFrameTimeouts', 'invalidImageFrames'].every(key =>
      Number.isSafeInteger(after.parser?.[key]) && after.parser[key] === diagBefore.parser?.[key]),
    'VM epoch or EV-MUX drop/timeout diagnostics changed')
    result = { check: 'F3', status: 'PASS', deviceId: before.identity.deviceId, board: artifact.board,
      sourceCommit: artifact.sourceCommit, appSha256: artifact.appSha256, modelSha256: modelSha,
      fixtureSha256: hash(fixture), usb, screen, ...validateF3(events, control, video, timeline, pressureBytes) }
  } catch (error) {
    testError = error
  } finally {
    abort.abort()
    await Promise.allSettled(active)
    try {
      if (fixtureLoaded) {
        const cleanupSignal = AbortSignal.timeout(10000)
        if (touchedDevice && testError) await call('cleanup', [], 6000, cleanupSignal)
        const cleanup = await execute(`globals().pop('${namespace}',None);print('MOSAICO_CLEAN')`, 3000, cleanupSignal)
        requireCondition(cleanup.trim() === 'MOSAICO_CLEAN', 'Could not release the fixture namespace')
      }
    } catch (error) {
      cleanupError = error
    } finally {
      unsubscribe.forEach(remove => remove())
      try { await device.disconnect() } catch (error) { cleanupError ??= error } finally {
        process.removeListener('SIGINT', stop)
        process.removeListener('SIGTERM', stop)
        await writeFile(join(out, 'device-events.json'), JSON.stringify({ events, timeline, control, progress }, null, 2) + '\n')
      }
    }
  }
  if (testError || cleanupError) {
    const error = testError ?? cleanupError
    await writeFile(join(out, 'receipt.json'), JSON.stringify({ check: 'F3', status: 'FAIL', reason: error.message, cleanupError: cleanupError?.message }) + '\n')
    throw error
  }
  await writeFile(join(out, 'receipt.json'), JSON.stringify(result, null, 2) + '\n')
  console.log(JSON.stringify(result))
}

if (process.argv[1] && resolve(process.argv[1]) === fileURLToPath(import.meta.url)) {
  main(process.argv.slice(2)).catch(error => { console.error(error.message); process.exitCode = 1 })
}
