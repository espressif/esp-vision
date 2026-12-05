// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import { createHash } from 'node:crypto'
import { realpath } from 'node:fs/promises'
import { evReplExecInputBytes, EV_REPL_INPUT_MAX_BYTES } from '../src/evrepl.js'
import { inventory } from '../src/node.js'

export const USJ_CHECKS = Object.freeze(['usj_burst', 'usj_reconnect'])
const failure = (code, message) => Object.assign(new Error(message), { code })
const sha256 = input => createHash('sha256').update(input).digest('hex')
const canonical = async path => { try { return await realpath(path) } catch { return path } }

async function inspectUsjEndpoint(options, { signal, discover }) {
  if (!options.serial || options.tcp || options.role !== 'usj') {
    throw failure('USJ_REQUIRED', 'Select one USB Serial/JTAG serial endpoint with --role usj')
  }
  const selected = await canonical(options.serial)
  const found = await discover({ interfaces: ['usj'], probe: false, timeout: 3000, signal })
  if (!found.sourcesAvailable || found.warnings.length) {
    throw failure('USJ_INVENTORY_UNAVAILABLE', 'Could not enumerate the USB Serial/JTAG endpoint')
  }
  const matches = []
  for (const row of found.devices) {
    if (row.interface === 'usj' && row.usb?.vendorId === 0x303a &&
        row.usb.productId === 0x1001 && await canonical(row.address) === selected) matches.push(row)
  }
  if (matches.length !== 1) throw failure('USJ_ENDPOINT_MISMATCH', 'Selected endpoint has no unique USB Serial/JTAG descriptor')
  return { interface: 'usj', vendorId: '303a', productId: '1001' }
}

function streamLines(marker) {
  return Array.from({ length: 64 }, (_value, index) => `${marker}:${index}:${'0123456789abcdef'.repeat(4)}`).join('\n')
}

function streamSource(marker) {
  const loop = `for i in range(64): print('${marker}:'+str(i)+':'+'0123456789abcdef'*4)`
  return `exec(${JSON.stringify(loop)},{})`
}

function parserCounters({ runtime }) {
  const { droppedFrames, incompleteFrameTimeouts } = runtime.parser ?? {}
  if (![droppedFrames, incompleteFrameTimeouts].every(value => Number.isSafeInteger(value) && value >= 0)) {
    throw failure('USJ_DIAGNOSTICS_MISSING', 'Missing parser drop or timeout counters')
  }
  return { droppedFrames, incompleteFrameTimeouts }
}

function sameCounters(before, after) {
  if (Object.keys(before).some(key => before[key] !== after[key])) {
    throw failure('USJ_PARSER_ERRORS', 'Dropped frames or incomplete-frame timeouts changed during the USJ check')
  }
}

function requireFirmwareUsjOwner(info) {
  const sinks = info.capabilities?.sinks
  const owners = Array.isArray(sinks) ? sinks.filter(sink => sink?.owner === true) : []
  const [owner] = owners
  if (owners.length !== 1 || owner.id !== 'usj' || owner.kind !== 'usb_serial_jtag' || owner.supported !== true) {
    throw failure('USJ_OWNER_MISMATCH', 'Firmware did not report USB Serial/JTAG as the session owner')
  }
  return owner.id
}

/** Use the same public facade and REPL size calculator as the other HIL checks. */
export async function runUsjCheck(name, device, options, { signal, nonce, discover = inventory } = {}) {
  if (!USJ_CHECKS.includes(name)) throw failure('UNKNOWN_CHECK', 'Unknown USB Serial/JTAG check')
  if (!/^[a-f0-9]{16}$/.test(nonce ?? '')) throw failure('USJ_NONCE', 'Expected a hardware-check nonce')
  const endpoint = await inspectUsjEndpoint(options, { signal, discover })
  const inspect = () => device.inspect({ fields: ['identity', 'capabilities', 'runtime'], signal })
  const before = await inspect()
  const { identity } = before
  const vmEpoch = before.runtime?.vmEpoch
  const sameRuntime = info => {
    if (!identity?.deviceId || !identity.board || !identity.firmwareVersion ||
        ['deviceId', 'board', 'firmwareVersion'].some(key => info.identity?.[key] !== identity[key])) {
      throw failure('USJ_IDENTITY_CHANGED', 'Expected the same complete board identity throughout the check')
    }
    if (info.runtime?.role !== 'usj' || info.runtime.vmReady !== true ||
        !Number.isSafeInteger(vmEpoch) || vmEpoch < 1 || info.runtime.vmEpoch !== vmEpoch) {
      throw failure('USJ_VM_CHANGED', 'Expected a ready USJ VM with its original epoch')
    }
    return parserCounters(info)
  }
  const counters = sameRuntime(before)
  const firmwareOwner = requireFirmwareUsjOwner(before)
  const advertised = before.capabilities?.limits?.replInputMax
  if (!Number.isSafeInteger(advertised) || advertised <= 0) throw failure('USJ_INPUT_LIMIT', 'Missing negotiated REPL input limit')
  const limit = Math.min(advertised, EV_REPL_INPUT_MAX_BYTES)
  const execute = async (source, expected, operationSignal = signal) => {
    const inputBytes = evReplExecInputBytes(source)
    if (inputBytes > limit) throw failure('USJ_INPUT_LIMIT', 'Check source exceeds the negotiated RAM REPL budget')
    const result = await device.python.execute({ source, timeout: 10000, maxOutputChars: 16384, signal: operationSignal })
    // The public API normalizes carriage returns. The REPL result may retain
    // one final line break after print(), while any extra output fails.
    const output = result.output?.replace(/\n$/, '')
    if (!result.ok || result.outputTruncated || output !== expected) {
      throw failure('USJ_ROUNDTRIP_MISMATCH', 'Missing, repeated or corrupted output for the current USJ command')
    }
    return { inputBytes, outputBytes: Buffer.byteLength(result.output, 'utf8') }
  }
  const evidence = { ...endpoint, firmwareOwner, deviceId: identity.deviceId, board: identity.board, vmEpoch }
  if (name === 'usj_burst') {
    const rounds = 100
    const sizes = { short: 0, nearLimit: 0, stream: 0 }
    let inputBytes = 0, outputBytes = 0, largestInput = 0
    const transcript = createHash('sha256')
    for (let round = 0; round < rounds; round++) {
      signal?.throwIfAborted()
      const marker = `EV_USJ_${nonce}_${round}`
      const kind = ['short', 'nearLimit', 'stream'][round % 3]
      let source, expected
      if (kind === 'stream') {
        source = streamSource(marker)
        expected = streamLines(marker)
      } else {
        const command = payload => `print(${JSON.stringify(marker + ':')}+__import__('binascii').hexlify(__import__('hashlib').sha256(b'${payload}').digest()).decode())`
        const bytes = kind === 'nearLimit' ? limit - evReplExecInputBytes(command('')) : 8
        if (bytes < 8) throw failure('USJ_INPUT_LIMIT', 'REPL limit cannot fit the SHA-256 command')
        const payload = ('0123456789abcdef' + marker).repeat(Math.ceil(bytes / 16)).slice(0, bytes)
        source = command(payload)
        expected = `${marker}:${sha256(payload)}`
      }
      const sample = await execute(source, expected)
      inputBytes += sample.inputBytes
      outputBytes += sample.outputBytes
      largestInput = Math.max(largestInput, sample.inputBytes)
      sizes[kind]++
      transcript.update(source).update('\0').update(expected).update('\0')
      sameCounters(counters, sameRuntime(await inspect()))
    }
    return { ...evidence, rounds, ...sizes, inputBytes, outputBytes, largestInput, replInputMax: limit,
      droppedFrames: 0, incompleteFrameTimeouts: 0, transcriptSha256: transcript.digest('hex') }
  }

  const cycles = 10
  const variable = `_evusj_${nonce}`
  const sentinel = `EV_USJ_KEEP_${nonce}`
  let caught
  try {
    await execute(`${variable}=${JSON.stringify(sentinel)};print(${variable})`, sentinel)
    for (let cycle = 0; cycle < cycles; cycle++) {
      signal?.throwIfAborted()
      const stream = `EV_USJ_STREAM_${nonce}_${cycle}`
      const current = sameRuntime(await inspect())
      await execute(streamSource(stream), streamLines(stream))
      sameCounters(current, sameRuntime(await inspect()))
      await device.disconnect()
      await device.connect({ role: 'usj', timeout: 15000, signal })
      const reconnected = await inspect()
      const connected = sameRuntime(reconnected)
      requireFirmwareUsjOwner(reconnected)
      const suffix = `:${cycle}`
      await execute(`print(${variable}+${JSON.stringify(suffix)})`, sentinel + suffix)
      sameCounters(connected, sameRuntime(await inspect()))
    }
    return { ...evidence, cycles, vmStatePreserved: true, freshMarkers: true }
  } catch (error) {
    caught = error
    throw error
  } finally {
    // Cleanup must work after the overall check is cancelled or reconnect fails.
    const cleanupSignal = AbortSignal.timeout(10000)
    try {
      try {
        await device.inspect({ fields: ['runtime'], signal: cleanupSignal })
      } catch (error) {
        if (error.code !== 'DEVICE_NOT_READY') throw error
        await device.connect({ role: 'usj', timeout: 5000, signal: cleanupSignal })
      }
      sameRuntime(await device.inspect({ fields: ['identity', 'runtime'], signal: cleanupSignal }))
      await execute(`globals().pop(${JSON.stringify(variable)},None);print('EV_USJ_CLEAN')`, 'EV_USJ_CLEAN', cleanupSignal)
    } catch (error) {
      throw Object.assign(failure('USJ_CLEANUP_FAILED', caught
        ? `USJ sentinel cleanup failed after ${caught.code ?? 'USJ check failure'}`
        : 'USJ sentinel cleanup failed'), { cause: error })
    }
  }
}
