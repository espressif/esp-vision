// SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
// SPDX-License-Identifier: Apache-2.0
import assert from 'node:assert/strict'
import test from 'node:test'
import { serialTransport } from '../src/browser.js'

const releaseLines = [{ requestToSend: false }, { dataTerminalReady: false }]

class Port extends EventTarget {
  opens = []
  openOptions = []
  closes = 0
  writes = []
  lines = []
  rejected = []
  async open(options) {
    const { baudRate } = options
    this.openOptions.push(options)
    this.opens.push(baudRate)
    if (this.rejected.includes(baudRate)) throw new Error('unsupported speed')
    assert.ok(!this.readable && !this.writable)
    this.readable = new ReadableStream({ start: controller => { this.input = controller } })
    this.writable = new WritableStream({ write: async bytes => {
      if (this.writeGate) await this.writeGate
      this.writes.push(new Uint8Array(bytes))
    } })
  }
  async close() {
    assert.ok(!this.readable?.locked, 'read lock must be released before SerialPort.close')
    assert.ok(!this.writable?.locked, 'write lock must be released before SerialPort.close')
    this.readable = this.writable = null
    this.closes++
  }
  async setSignals(signals) { this.lines.push(signals) }
  forget() { throw new Error('Internal retune must preserve browser authorization') }
}

test('browser runtime adapter is passive and reopens its authorized port without disconnect events', async () => {
  const port = new Port(), transport = serialTransport({ port }), data = [], events = []
  assert.deepEqual(port.opens, [])
  const unsubscribe = transport.subscribe({ data: bytes => data.push(...bytes), close: () => events.push('close'), error: error => events.push(error.code) })
  await transport.connect()
  assert.deepEqual(port.opens, [115200])
  port.input.enqueue(new Uint8Array([1, 2]))
  await transport.setBaudRate(2000000)
  port.input.enqueue(new Uint8Array([3, 4]))
  await transport.writeBytes(new Uint8Array([5, 6]))
  assert.deepEqual(data, [1, 2, 3, 4])
  assert.deepEqual(port.opens, [115200, 2000000])
  assert.deepEqual(port.openOptions, [{ baudRate: 115200, bufferSize: 256 * 1024 }, { baudRate: 2000000, bufferSize: 256 * 1024 }])
  assert.equal(port.closes, 1)
  assert.deepEqual(events, [])
  assert.deepEqual(transport.getDiagnostics(), { baudRate: 2000000, connected: true, reopening: false })
  assert.deepEqual(port.lines, [...releaseLines, ...releaseLines])
  await transport.disconnect()
  await transport.disconnect()
  assert.equal(port.closes, 2)
  assert.deepEqual(events, [])
  unsubscribe()
})

test('browser retune waits for writes to finish and a rejected rate can reopen baseline', async () => {
  const port = new Port(), transport = serialTransport({ port })
  transport.subscribe({})
  await transport.connect()
  let release
  port.writeGate = new Promise(resolve => { release = resolve })
  const writing = transport.writeBytes(new Uint8Array([0xff, 0, 0x1e]))
  const changing = transport.setBaudRate(2000000)
  await new Promise(resolve => setTimeout(resolve, 1))
  assert.equal(port.closes, 0)
  release()
  await writing
  await changing
  assert.deepEqual(port.writes[0], new Uint8Array([0xff, 0, 0x1e]))
  port.rejected.push(1500000)
  await assert.rejects(transport.setBaudRate(1500000), /unsupported speed/)
  await transport.setBaudRate(115200)
  assert.equal(transport.getDiagnostics().baudRate, 115200)
  assert.deepEqual(port.opens, [115200, 2000000, 1500000, 115200])
  await transport.disconnect()
})

test('physical browser disconnect is reported while internal reopen remains subscribed', async () => {
  const port = new Port(), transport = serialTransport({ port }), events = []
  transport.subscribe({ close: () => events.push('close') })
  await transport.connect()
  await transport.setBaudRate(921600)
  assert.deepEqual(events, [])
  port.dispatchEvent(new Event('disconnect'))
  assert.deepEqual(events, ['close'])
  await transport.disconnect()
})

test('native USB ports without modem control lines can still connect', async () => {
  const port = new Port()
  port.setSignals = async () => { throw Object.assign(new Error('No control lines'), { name: 'NotSupportedError' }) }
  const transport = serialTransport({ port })
  await transport.connect()
  await transport.writeBytes(new Uint8Array([1]))
  assert.deepEqual(port.writes, [new Uint8Array([1])])
  await transport.disconnect()
})

test('browser cancellation releases a port that finishes opening late', async () => {
  const port = new Port(), original = port.open.bind(port), transport = serialTransport({ port })
  let finish
  const started = new Promise(resolve => {
    port.open = async options => { await new Promise(release => { finish = release; resolve() }); await original(options) }
  })
  const controller = new AbortController()
  const connecting = transport.connect({ signal: controller.signal })
  await started
  controller.abort()
  await assert.rejects(connecting, { name: 'AbortError' })
  await transport.disconnect()
  finish()
  await new Promise(resolve => setTimeout(resolve, 1))
  assert.equal(port.closes, 1)
  assert.equal(port.readable, null)
})

test('an aborted retune cannot complete later at a stale rate after baseline recovery', async () => {
  const port = new Port(), original = port.open.bind(port), transport = serialTransport({ port }), controller = new AbortController()
  await transport.connect()
  let finish
  const started = new Promise(resolve => {
    port.open = async options => {
      if (options.baudRate === 2000000) await new Promise(release => { finish = release; resolve() })
      await original(options)
    }
  })
  const changing = transport.setBaudRate(2000000, { signal: controller.signal })
  await started
  controller.abort()
  const failed = assert.rejects(changing, { name: 'AbortError' })
  const recovery = transport.setBaudRate(115200)
  finish()
  await failed
  await recovery
  assert.deepEqual(port.opens, [115200, 2000000, 115200])
  assert.equal(port.closes, 2, 'the stale high-rate open is closed before baseline is acquired')
  assert.equal(transport.getDiagnostics().baudRate, 115200)
  await transport.disconnect()
})

class Bridge extends Port {
  getInfo() { return { usbVendorId: 0x10c4, usbProductId: 0xea60 } }
  failRead(name = 'BufferOverrunError') {
    const error = new DOMException('Read failed', name)
    this.input.error(error)
    this.readable = new ReadableStream({ start: controller => { this.input = controller } })
    return error
  }
}

test('runtime serial releases RTS before DTR on open and retune, with an explicit opt-out', async () => {
  const port = new Bridge(), transport = serialTransport({ port })
  await transport.connect()
  assert.deepEqual(port.lines, releaseLines)
  await transport.setBaudRate(2000000)
  assert.deepEqual(port.lines, [...releaseLines, ...releaseLines])
  await transport.disconnect()
  assert.equal(serialTransport({ port, allowReopenRetune: false }).setBaudRate, undefined)
})

test('cancelling a bridge open after RTS release still releases DTR before closing', async () => {
  for (const retune of [false, true]) {
    const controller = new AbortController(), port = new Bridge()
    const transport = serialTransport({ port })
    if (retune) await transport.connect()
    const events = []
    port.setSignals = async lines => {
      events.push(lines)
      if (lines.requestToSend === false) controller.abort()
    }
    const close = port.close.bind(port)
    port.close = async () => { events.push('close'); await close() }
    const options = { signal: controller.signal }
    await assert.rejects(retune ? transport.setBaudRate(2000000, options) : transport.connect(options),
      { name: 'AbortError' })
    await transport.disconnect()
    assert.deepEqual(events, [...(retune ? ['close'] : []), ...releaseLines, 'close'])
  }
})

test('a cancelled late bridge open releases both lines before close without starting I/O', async () => {
  const port = new Bridge(), controller = new AbortController(), transport = serialTransport({ port })
  const original = port.open.bind(port), started = Promise.withResolvers(), gate = Promise.withResolvers()
  const closed = Promise.withResolvers()
  port.open = async options => { started.resolve(); await gate.promise; await original(options) }
  port.close = async () => closed.resolve([...port.lines, port.readable.locked, port.writable.locked])
  const connecting = transport.connect({ signal: controller.signal })
  await started.promise
  controller.abort()
  await assert.rejects(connecting, { name: 'AbortError' })
  await transport.disconnect()
  gate.resolve()
  assert.deepEqual(await closed.promise, [...releaseLines, false, false])
  assert.deepEqual(port.writes, [])
})

test('a rejected line update stops the sequence and closes without writing', async () => {
  for (const step of [1, 2]) {
    const port = new Bridge(), transport = serialTransport({ port }), cause = new Error('modem control failed')
    port.setSignals = async lines => {
      port.lines.push(lines)
      if (port.lines.length === step) throw cause
    }
    await assert.rejects(transport.connect(), { code: 'SERIAL_SIGNALS', cause })
    assert.deepEqual(port.lines, releaseLines.slice(0, step))
    assert.equal(port.closes, 1)
    assert.deepEqual(port.writes, [])
  }
})

test('a port with no line API can connect, but a partial release must fail closed', async () => {
  const port = new Port(), transport = serialTransport({ port })
  port.setSignals = undefined
  await transport.connect()
  await transport.disconnect()
  const cause = new DOMException('DTR unsupported', 'NotSupportedError')
  port.setSignals = async lines => {
    port.lines.push(lines)
    if ('dataTerminalReady' in lines) throw cause
  }
  await assert.rejects(transport.connect(), { code: 'SERIAL_SIGNALS', cause })
  assert.deepEqual(port.lines, releaseLines)
  assert.equal(port.closes, 2)
  assert.deepEqual(port.writes, [])
})

test('all roles release RTS before DTR without reading USB descriptors', async () => {
  for (const role of ['usb', 'usj', 'uart', 'unknown']) {
    const port = new Port()
    port.getInfo = () => assert.fail('runtime open must not query the USB vendor ID')
    const transport = serialTransport({ port })
    await transport.connect({ role })
    assert.deepEqual(port.lines, releaseLines)
    await transport.disconnect()
  }
})

test('an explicit double release also waits for RTS before clearing DTR', async () => {
  const port = new Port(), gate = Promise.withResolvers(), started = Promise.withResolvers()
  const signals = Object.freeze({ dataTerminalReady: false, requestToSend: false, break: false })
  const transport = serialTransport({ port, signals })
  port.setSignals = async lines => {
    port.lines.push(lines)
    if (port.lines.length === 1) { started.resolve(); await gate.promise }
  }
  const opening = transport.connect()
  await started.promise
  assert.deepEqual(port.lines, releaseLines.slice(0, 1))
  gate.resolve()
  await opening
  assert.deepEqual(port.lines, [{ requestToSend: false }, { dataTerminalReady: false, break: false }])
  await transport.disconnect()
})

test('explicit signal settings override the runtime defaults', async () => {
  const port = new Bridge(), signals = { dataTerminalReady: true }
  const transport = serialTransport({ port, signals })
  await transport.connect()
  assert.deepEqual(port.lines, [signals])
  await transport.disconnect()
})

for (const vid of [0x10c4, 0x303a, undefined]) {
  test(`startup overrun replaces only the reader for vendor ID ${vid}`, async () => {
    const port = new Bridge()
    port.getInfo = () => ({ usbVendorId: vid })
    const transport = serialTransport({ port }), events = []
    transport.subscribe({ data: bytes => events.push(...bytes), startupReadGap: () => events.push('gap'),
      error: error => events.push(error.code), close: () => events.push('close') })
    await transport.connect()
    const { readable, writable } = port
    port.input.enqueue(Uint8Array.of(1))
    await Promise.resolve()
    port.failRead()
    port.input.enqueue(Uint8Array.of(2))
    await new Promise(resolve => setImmediate(resolve))
    assert.deepEqual(events, [1, 'gap', 2])
    assert.equal(readable.locked, false)
    assert.equal(port.writable, writable)
    assert.ok(writable.locked)
    assert.equal(port.closes, 0)
    assert.deepEqual(port.opens, [115200])
    assert.deepEqual(port.lines, releaseLines)
    await transport.writeBytes(Uint8Array.of(3))
    assert.deepEqual(port.writes, [Uint8Array.of(3)])
    await transport.disconnect()
  })
}

test('repeated, post-write and fatal read failures retain SERIAL_READ and the cause', async () => {
  for (const scenario of ['repeat', 'writing', 'unavailable', 'other']) {
    const port = new Bridge(), errors = [], gaps = []
    const transport = serialTransport({ port })
    transport.subscribe({ error: error => errors.push(error), startupReadGap: () => gaps.push(true) })
    await transport.connect()
    if (scenario === 'repeat') {
      port.failRead()
      await new Promise(resolve => setImmediate(resolve))
    }
    if (scenario === 'writing') await transport.writeBytes(Uint8Array.of(1))
    const cause = port.failRead(scenario === 'other' ? 'FramingError' : 'BufferOverrunError')
    if (scenario === 'unavailable') port.readable = null
    await new Promise(resolve => setImmediate(resolve))
    assert.equal(gaps.length, scenario === 'repeat' ? 1 : 0, scenario)
    assert.deepEqual(errors.map(error => error.code), ['SERIAL_READ'], scenario)
    assert.equal(errors[0].cause, cause)
    await transport.disconnect()
  }
})

for (const outcome of ['BufferOverrunError', 'FramingError', 'EOF']) {
  test(`retune forwards immediate ${outcome} from the new reader`, async () => {
    const events = []
    const cause = new DOMException('New stream failed', outcome)
    class FailingBridge extends Bridge {
      async open(options) {
        await super.open(options)
        if (options.baudRate !== 2000000) return
        if (outcome === 'EOF') this.input.close()
        else this.input.error(cause)
      }
    }
    const transport = serialTransport({ port: new FailingBridge() })
    transport.subscribe({
      error: error => events.push(error),
      close: () => events.push('close'),
      startupReadGap: () => events.push('gap'),
    })
    try {
      await transport.connect()
      await transport.writeBytes(Uint8Array.of(1))
      await transport.setBaudRate(2000000)
      await new Promise(resolve => setImmediate(resolve))
      assert.equal(events.length, 1)
      if (outcome === 'EOF') assert.equal(events[0], 'close')
      else {
        assert.equal(events[0].code, 'SERIAL_READ')
        assert.equal(events[0].cause, cause)
      }
    } finally {
      await transport.disconnect()
    }
  })
}
