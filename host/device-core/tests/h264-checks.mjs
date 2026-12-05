// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import { execFile } from 'node:child_process'
import { createHash } from 'node:crypto'
import { readFile } from 'node:fs/promises'
import { evReplExecInputBytes, EV_REPL_INPUT_MAX_BYTES } from '../src/evrepl.js'
import { loadFixture } from './fixture-loader.mjs'

export const H264_CHECKS = Object.freeze(['h264_color_replay', 'h264_reopen'])
const WIDTH = 320
const HEIGHT = 240
const GOP = 15
const FRAME_BYTES = WIDTH * HEIGHT * 3
const MAX_CAPTURE = 400000
// RGB sample rows from the fixed dark-motion replay on both P4X-EYE boards.
const INPUT_SAMPLE_HASH = {
  6: '53dac5eaffb8afd16af8e9b41df0bfca67b3aecbb7cd5f8b250b6fcaf203ccdb',
  36: 'd5983f7026801ac712f00aa5fdd4e94dd8e5a5c1a3466c6d162349baf1dca139',
}
const failure = (code, message) => Object.assign(new Error(message), { code })
const digest = bytes => createHash('sha256').update(bytes).digest('hex')

function invoke(tool, args, input, signal, maxBuffer = 1048576) {
  return new Promise((resolve, reject) => {
    const child = execFile(tool, args, { encoding: 'buffer', timeout: 20000, maxBuffer, signal }, (error, stdout) => {
      if (signal?.aborted) reject(signal.reason)
      else if (error) reject(failure(error.code === 'ENOENT' ? 'H264_DECODER_MISSING' : 'H264_DECODE_FAILED', `${tool} did not complete successfully`))
      else resolve(stdout)
    })
    child.stdin?.on('error', () => { /* execFile reports a failed decode from the child exit status. */ })
    child.stdin?.end(input)
  })
}

function json(value) {
  try { return JSON.parse(value) } catch { throw failure('H264_REPORT_INVALID', 'Invalid JSON in H.264 check output') }
}

export function parseH264Fixture(output, nonce, count) {
  const lines = output.trimEnd().split('\n')
  if (!lines[0]?.startsWith('EV_H264_META ') || !lines.at(-1)?.startsWith('EV_H264_DONE ')) {
    throw failure('H264_REPORT_INVALID', 'Missing H.264 check metadata or completion marker')
  }
  const meta = json(lines[0].slice('EV_H264_META '.length))
  const done = json(lines.at(-1).slice('EV_H264_DONE '.length))
  if (meta?.nonce !== nonce || done?.nonce !== nonce || !Array.isArray(meta.frames) ||
      meta.frames.length !== count || ![done.psramBefore, done.psramAfter].every(value => Number.isSafeInteger(value) && value > 0) ||
      !Number.isSafeInteger(meta.bytes) || meta.bytes <= 0 || meta.bytes > MAX_CAPTURE) {
    throw failure('H264_REPORT_INVALID', 'H.264 run identity, frame count, size or heap observations are invalid')
  }
  const parts = []
  let offset = 0
  for (const line of lines.slice(1, -1)) {
    const match = /^EV_H264_PART (\d+) ([A-Za-z0-9+/]+={0,2})$/.exec(line)
    if (!match || Number(match[1]) !== offset) throw failure('H264_REPORT_INVALID', 'H.264 chunks are missing, duplicated or reordered')
    const bytes = Buffer.from(match[2], 'base64')
    if (!bytes.length || bytes.length > 570 || bytes.toString('base64') !== match[2]) {
      throw failure('H264_REPORT_INVALID', 'Invalid H.264 chunk payload')
    }
    parts.push(bytes)
    offset += bytes.length
  }
  const clip = Buffer.concat(parts, offset)
  if (offset !== meta.bytes || digest(clip) !== meta.sha256) throw failure('H264_REPORT_INVALID', 'H.264 stream size or SHA-256 differs from the device report')
  if (meta.frames.some((frame, index) => frame?.index !== index || !Number.isSafeInteger(frame.bytes) || frame.bytes <= 0 ||
      !Number.isSafeInteger(frame.elapsedUs) || frame.elapsedUs <= 0 || frame.keyframe !== (index % GOP === 0)) ||
      meta.frames.reduce((size, frame) => size + frame.bytes, 0) !== offset) {
    throw failure('H264_REPORT_INVALID', 'Per-frame size, timing or keyframe report is invalid')
  }
  const inputSha256 = digest(JSON.stringify(meta.frames.map(frame => frame.input)))
  if (inputSha256 !== INPUT_SAMPLE_HASH[count]) throw failure('H264_INPUT_MISMATCH', 'Rendered motion chart samples differ from the fixed two-board reference')
  const times = meta.frames.map(frame => frame.elapsedUs).sort((a, b) => a - b)
  const middle = Math.floor(times.length / 2)
  const p50Us = times.length % 2 ? times[middle] : (times[middle - 1] + times[middle]) / 2
  return { clip, inputSha256, p50Us, p95Us: times[Math.ceil(times.length * 0.95) - 1],
    psramBefore: done.psramBefore, psramAfter: done.psramAfter }
}

export async function decodeH264(clip, frames, signal) {
  const format = ['-v', 'error', '-f', 'h264', '-i', 'pipe:0']
  const [metadata, raw] = await Promise.all([
    invoke('ffprobe', [...format, '-select_streams', 'v:0', '-show_entries', 'frame=width,height,key_frame', '-of', 'json'], clip, signal),
    invoke('ffmpeg', ['-xerror', ...format, '-pix_fmt', 'rgb24', '-threads', '1', '-f', 'rawvideo', 'pipe:1'],
      clip, signal, FRAME_BYTES * frames + FRAME_BYTES),
  ])
  const decoded = json(metadata.toString('utf8')).frames
  if (!Array.isArray(decoded) || decoded.length !== frames || raw.length !== frames * FRAME_BYTES ||
      decoded.some((frame, index) => frame.width !== WIDTH || frame.height !== HEIGHT || frame.key_frame !== Number(index % GOP === 0))) {
    throw failure('H264_FRAME_MISMATCH', 'Decoded H.264 dimensions, frame count or keyframes differ from configuration')
  }
  const report = []
  for (let frame = 0; frame < frames; frame++) {
    const sums = [0, 0, 0]
    const end = (frame + 1) * FRAME_BYTES
    for (let pixel = frame * FRAME_BYTES; pixel < end; pixel += 3) {
      sums[0] += raw[pixel]
      sums[1] += raw[pixel + 1]
      sums[2] += raw[pixel + 2]
    }
    const average = sums.map(value => Math.round(value * 10 / (WIDTH * HEIGHT)) / 10)
    const chroma = Math.min(average[0], average[2])
    report.push({ index: frame, rgbMean: average, magenta: chroma >= 150 && chroma - average[1] >= 80 })
  }
  return { frames, width: WIDTH, height: HEIGHT, keyframes: decoded.flatMap((frame, i) => frame.key_frame ? [i] : []),
    magentaFrames: report.filter(frame => frame.magenta).map(frame => frame.index), report, clipSha256: digest(clip) }
}

export async function runH264Check(name, device, { signal, nonce, report }) {
  if (!H264_CHECKS.includes(name) || !/^[a-f0-9]{16}$/.test(nonce ?? '')) {
    throw failure('H264_ARGUMENT', 'Invalid H.264 check or hardware-check nonce')
  }
  const { identity, capabilities, runtime } = await device.inspect({ fields: ['identity', 'capabilities', 'runtime'], signal })
  if (identity?.board !== 'ESP32_P4X_EYE' || !identity.deviceId || runtime?.vmReady !== true) {
    throw failure('H264_TARGET_MISMATCH', 'Select an ESP32_P4X_EYE with a ready MicroPython VM')
  }
  const advertised = capabilities?.limits?.replInputMax
  if (!Number.isSafeInteger(advertised) || advertised <= 0) throw failure('REPL_INPUT_LIMIT', 'Missing negotiated REPL input limit')
  const inputLimit = Math.min(advertised, EV_REPL_INPUT_MAX_BYTES)
  const versions = await Promise.all(['ffmpeg', 'ffprobe'].map(tool => invoke(tool, ['-version'], null, signal)))
  const fixtureSource = await readFile(new URL('./fixtures/h264-checks.py', import.meta.url), 'utf8')
  const namespace = `_evh264_${nonce}`
  const execute = async (source, { timeout = 10000, maxOutputChars = 4096, operationSignal = signal } = {}) => {
    if (evReplExecInputBytes(source) > inputLimit) throw failure('REPL_INPUT_LIMIT', 'H.264 fixture command exceeds the negotiated REPL limit')
    const result = await device.python.execute({ source, signal: operationSignal, timeout, maxOutputChars })
    if (!result.ok || result.outputTruncated) throw failure('H264_FIXTURE_FAILED', 'H.264 test output is incomplete')
    return result.output
  }
  let primary
  try {
    await loadFixture(fixtureSource, { namespace, nonce, inputLimit, execute, signal, report, entryPoints: ['run_h264'] })
    const count = name === 'h264_color_replay' ? 36 : 6
    const cycles = name === 'h264_color_replay' ? 1 : 3
    const rounds = []
    for (let cycle = 0; cycle < cycles; cycle++) {
      const runNonce = `${nonce}-${name}-${cycle}`
      const output = await execute(`${namespace}['run_h264'](${JSON.stringify(runNonce)},${count})`, { timeout: 95000, maxOutputChars: MAX_CAPTURE })
      const { clip, ...timing } = parseH264Fixture(output, runNonce, count)
      const decoded = await decodeH264(clip, count, signal)
      const current = await device.inspect({ fields: ['identity', 'runtime'], signal })
      if (current.identity?.deviceId !== identity.deviceId || current.runtime?.vmEpoch !== runtime.vmEpoch) {
        throw failure('H264_TARGET_CHANGED', 'Device identity or VM epoch changed during the H.264 check')
      }
      const details = { cycle: cycle + 1, ...timing, ...decoded }
      report({ check: name, event: 'measurement', ...details })
      if (details.magentaFrames.length) throw failure('H264_MAGENTA', 'H.264 dark-frame replay decoded magenta frames')
      rounds.push(details)
    }
    // Compare warm runs and flag large retained allocations. The input and
    // output together reserve more than 256 KiB, excluding driver allocations.
    if (rounds.length > 1 && Math.max(...rounds.map(round => round.psramAfter)) - rounds.at(-1).psramAfter > 65536) {
      throw failure('H264_HEAP_DROP', 'PSRAM declined by more than 64 KiB across warm reopen rounds')
    }
    return { cycles, board: identity.board, deviceId: identity.deviceId, vmEpoch: runtime.vmEpoch,
      fixtureSha256: digest(fixtureSource), decoderVersions: versions.map(v => v.toString().split('\n')[0]), rounds }
  } catch (error) {
    primary = error
    throw error
  } finally {
    try {
      const clean = 'EV_H264_CLEAN_' + nonce
      const result = await execute(`globals().pop(${JSON.stringify(namespace)},None);print('${clean}')`,
        { timeout: 5000, operationSignal: AbortSignal.timeout(6000) })
      if (result.trimEnd() !== clean) throw failure('H264_CLEANUP_FAILED', 'H.264 fixture cleanup acknowledgement missing')
    } catch (error) {
      if (!primary) throw error
      report({ check: name, event: 'cleanup-failure', code: error.code ?? 'H264_CLEANUP_FAILED' })
    }
  }
}
