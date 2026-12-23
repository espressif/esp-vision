// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0

import { signalFailure } from './serial_policy.js'

const failure = (code, message) => Object.assign(new Error(message), { code })
const cancelled = signal => signal?.reason instanceof Error ? signal.reason
  : Object.assign(new Error('Serial operation cancelled'), { name: 'AbortError' })

async function releaseLines(port, dtrSignals) {
  if (!port.setSignals) return
  // Chromium can clear DTR first in a combined call. With RTS still asserted
  // this can reset an ESP even on native USB-Serial-JTAG.
  try { await port.setSignals({ requestToSend: false }) }
  catch (cause) {
    if (cause?.name === 'NotSupportedError') return
    throw signalFailure('RTS', cause)
  }
  try { await port.setSignals(dtrSignals) }
  catch (cause) { throw signalFailure('DTR', cause) }
}

/** Passive Web Serial byte adapter. The UI supplies its already authorized port. */
export function serialTransport({ port, signals, allowReopenRetune = true, bufferSize = 256 * 1024 } = {}) {
  if (!port || typeof port.open !== 'function' || typeof port.close !== 'function') throw new TypeError('A browser SerialPort is required')
  let canRecoverOverrun = false
  if (!Number.isSafeInteger(bufferSize) || bufferSize <= 0 || bufferSize > 16 * 1024 * 1024) throw new RangeError('bufferSize must be between 1 byte and 16 MiB')
  let listener = null, reader = null, writer = null, reading = null
  let stopped = true, reopening = false, opened = false, opening = false, generation = 0, baudRate = 115200
  let queue = Promise.resolve()
  const ordered = operation => {
    const result = queue.then(operation)
    queue = result.catch(() => {})
    return result
  }
  const emit = (event, value) => listener?.[event]?.(value)
  const check = signal => {
    if (signal?.aborted) throw cancelled(signal)
    if (stopped) throw failure('SERIAL_CLOSED', 'Browser serial adapter is closed')
  }
  const disconnected = () => { if (!stopped) emit('close') }
  const stopStreams = async () => {
    generation += 1
    try { await reader?.cancel() } catch { /* Unplugged streams may already be errored. */ }
    await reading?.catch(() => {})
    reading = null
    reader = null
    if (writer) { writer.releaseLock(); writer = null }
  }
  const closePort = async () => {
    await stopStreams()
    if (opened) {
      await port.close()
      opened = false
    }
  }
  const startStreams = () => {
    const readable = port.readable
    if (!readable || !port.writable) throw failure('SERIAL_CLOSED', 'Browser serial streams are unavailable')
    // stopStreams invalidates the old reader before cancellation. The new
    // reader can already fail while the reopen is still completing.
    const active = ++generation
    const isCurrent = () => !stopped && active === generation
    let input = reader = readable.getReader()
    writer = port.writable.getWriter()
    reading = (async () => {
      try {
        while (isCurrent()) {
          let result
          try {
            result = await input.read()
          } catch (error) {
            if (!isCurrent()) return
            if (!canRecoverOverrun || error?.name !== 'BufferOverrunError') throw error
            // Web Serial replaces the failed receive stream. Keep the port and
            // writer open: reopening would toggle the bridge's control lines.
            canRecoverOverrun = false
            input.releaseLock()
            input = reader = null
            const next = port.readable
            if (!next || next === readable || next.locked) throw error
            input = reader = next.getReader()
            emit('startupReadGap')
            continue
          }
          if (!isCurrent()) return
          const { value, done } = result
          if (done) {
            emit('close')
            break
          }
          if (value?.byteLength) emit('data', value)
        }
      } catch (cause) {
        if (isCurrent()) {
          emit('error', Object.assign(failure('SERIAL_READ', 'Browser serial read failed'), { cause }))
        }
      } finally {
        input?.releaseLock()
        if (reader === input) reader = null
      }
    })()
  }
  const open = async (speed, signal) => {
    check(signal)
    opening = true
    try {
      await port.open({ baudRate: speed, bufferSize })
      opened = true
      const { requestToSend, ...remaining } = signals ?? { requestToSend: false, dataTerminalReady: false }
      if (requestToSend === false && remaining.dataTerminalReady === false) {
        // Finish the release even if a cancelled open resolves late.
        await releaseLines(port, remaining)
      } else {
        check(signal)
        try { await port.setSignals?.(signals) } catch { /* Custom settings remain best effort. */ }
      }
      check(signal)
      baudRate = speed
      startStreams()
    } catch (error) { await closePort().catch(() => {}); throw error }
    finally { opening = false }
  }
  return {
    subscribe(value) {
      if (listener) throw failure('TRANSPORT_BUSY', 'Already subscribed')
      listener = value
      return () => { if (listener === value) listener = null }
    },
    connect({ signal } = {}) {
      if (!stopped || opening || opened) return Promise.reject(failure('TRANSPORT_BUSY', 'Browser serial adapter is already connected'))
      stopped = false
      canRecoverOverrun = true
      port.addEventListener?.('disconnect', disconnected)
      const connecting = ordered(async () => {
        try { await open(115200, signal) }
        catch (error) {
          stopped = true
          port.removeEventListener?.('disconnect', disconnected)
          throw error
        }
      })
      if (!signal) return connecting
      return new Promise((resolve, reject) => {
        const abort = () => { stopped = true; port.removeEventListener?.('disconnect', disconnected); cleanup(); reject(cancelled(signal)) }
        const cleanup = () => signal.removeEventListener('abort', abort)
        signal.addEventListener('abort', abort, { once: true })
        connecting.then(value => { cleanup(); resolve(value) }, error => { cleanup(); reject(error) })
        if (signal.aborted) abort()
      })
    },
    writeBytes(bytes) {
      return ordered(async () => {
        check()
        if (!writer) throw failure('SERIAL_CLOSED', 'Browser serial writer is unavailable')
        // After the first request a receive gap may have lost a response.
        canRecoverOverrun = false
        await writer.write(bytes)
      })
    },
    ...(allowReopenRetune ? {
      setBaudRate(speed, { signal } = {}) {
        if (!Number.isSafeInteger(speed) || speed <= 0) return Promise.reject(new RangeError('baudRate must be a positive integer'))
        return ordered(async () => {
          check(signal)
          if (opened && baudRate === speed) return
          // Releasing both locks is required by Web Serial before close. Keep
          // subscribers attached; this internal reopen is not a device removal.
          canRecoverOverrun = false
          reopening = true
          try { await closePort(); await open(speed, signal) }
          finally { reopening = false }
        })
      },
    } : {}),
    disconnect() {
      stopped = true
      port.removeEventListener?.('disconnect', disconnected)
      // Web Serial cannot cancel open(). Do not block cancellation on it; the
      // late completion checks stopped and closes its newly acquired port.
      if (opening && !opened) return Promise.resolve()
      return ordered(closePort)
    },
    getDiagnostics() { return { baudRate, connected: opened, reopening } },
  }
}
